#include "zip_internal.h"

static unsigned u16(const uint8_t *p) { return p[0] | p[1] << 8; }
static unsigned u32(const uint8_t *p) { return u16(p) | u16(p+2) << 16; }

static int aes_method(int fd, unsigned pos, unsigned length)
{
    int method = -1;
    while (length) {
        uint8_t h[4], field[7];
        if (length < 4 || archive_exact(fd, pos, h, 4) || u16(h + 2) > length - 4)
            return -1;
        unsigned n = u16(h + 2);
        if (u16(h) == 0x9901) {
            if (method >= 0 || n != 7 || archive_exact(fd, pos + 4, field, 7) ||
                memcmp(field, "\x02\0AE\x03", 5))
                return -1;
            method = u16(field + 5);
        }
        pos += 4 + n;
        length -= 4 + n;
    }
    return method;
}

typedef struct {
    int aes;
    union {
        zip_aes_t keys;
        uint32_t classic[3];
    };
} cipher_t;

static void update(uint32_t k[3], uint8_t byte)
{
    k[0] = ~deflate_crc32(~k[0], &byte, 1);
    k[1] = (k[1] + (k[0] & 255)) * 134775813u + 1;
    byte = k[1] >> 24;
    k[2] = ~deflate_crc32(~k[2], &byte, 1);
}

static int decrypt(void *ctx, void *dst, unsigned n)
{
    reader_t *r = ctx;
    cipher_t *s = r->zip.cipher;
    int got = archive_pull(r, dst, n);
    if (got <= 0 || !s)
        return got;
    if (s->aes) {
        hmac_sha1_update(&s->keys.mac, dst, got);
        aes256_ctr_update(&s->keys.ctr, dst, got);
    } else {
        uint8_t *p = dst;
        for (int i = 0; i < got; i++) {
            unsigned t = (s->classic[2] & 65535) | 2;
            p[i] ^= (t * (t ^ 1)) >> 8;
            update(s->classic, p[i]);
        }
    }
    return got;
}

static int zip_data(void *ctx, const void *data, unsigned n)
{
    reader_t *r = ctx;
    r->zip.crc = deflate_crc32(r->zip.crc, data, n);
    r->zip.size += n;
    return r->sink.data(r->sink.ctx, data, n);
}

static int check_tag(hmac_sha1_t *mac, const uint8_t tag[10])
{
    uint8_t digest[20];
    hmac_sha1_finish(mac, digest);
    int ok = ciel_crypto_equal(digest, tag, 10);
    ciel_secret_clear(digest, sizeof(digest));
    return ok ? 0 : ZIP_ERR_AUTH;
}

static int payload(reader_t *r, const uint8_t *c, unsigned n, int dir, int method,
                   const char *password, cipher_t *cipher)
{
    unsigned flags = u16(c + 8), size = u32(c + 24);
    uint8_t header[18], tag[10];
    r->zip.cipher = flags & 1 ? cipher : NULL;
    if (flags & 1) {
        if (!password)
            return ZIP_ERR_PASSWORD;
        if (cipher->aes) {
            if (r->remaining < 28 || archive_pull(r, header, 18) != 18)
                return -1;
            int rc = zip_aes_init(&cipher->keys, password, header, 0);
            if (rc)
                return rc;
            r->remaining -= 10;
            if (archive_exact(r->fd, r->offset + r->remaining, tag, 10))
                return -1;
            /* Authenticate before any destination callback, then verify
             * again while consuming the file in case it changes. */
            hmac_sha1_t mac = cipher->keys.mac;
            for (unsigned pos = 0; pos < r->remaining;) {
                unsigned len = r->remaining - pos;
                if (len > sizeof(r->zip.scratch))
                    len = sizeof(r->zip.scratch);
                if (archive_exact(r->fd, r->offset + pos, r->zip.scratch, len)) {
                    ciel_secret_clear(&mac, sizeof(mac));
                    return -1;
                }
                hmac_sha1_update(&mac, r->zip.scratch, len);
                pos += len;
            }
            if (check_tag(&mac, tag))
                return ZIP_ERR_AUTH;
        } else {
            cipher->classic[0] = 0x12345678;
            cipher->classic[1] = 0x23456789;
            cipher->classic[2] = 0x34567890;
            while (*password)
                update(cipher->classic, *password++);
            if (decrypt(r, header, 12) != 12)
                return -1;
            if (header[11] != c[flags & 8 ? 13 : 19])
                return ZIP_ERR_BAD_PASSWORD;
        }
    }
    if ((method == ZIP_STORE && r->remaining != size) || archive_entry(r, n, size, dir))
        return -1;
    if (zip_codec((codec_stream_t){r, decrypt, zip_data}, method, 0, size, flags & 2) ||
        r->remaining || r->zip.size != size)
        return -1;
    if (cipher->aes)
        return check_tag(&cipher->keys.mac, tag);
    return r->zip.crc == u32(c + 16) ? 0 : -1;
}

/* Search backwards with overlapping windows rather than buffering a
 * potential 65535-byte comment. The directory must end at this record. */
static int directory(reader_t *r, unsigned *offset, unsigned *end, unsigned *count)
{
    uint8_t *buf = r->zip.scratch;
    const unsigned window = sizeof(r->zip.scratch);
    unsigned size = r->remaining, stop = size;
    unsigned floor = size > 65535 + 22 ? size - 65535 - 22 : 0;
    while (stop - floor >= 22) {
        unsigned start = stop - floor > window ? stop - window : floor;
        if (archive_exact(r->fd, start, buf, stop - start))
            return -1;
        for (unsigned i = stop - start - 21; i--;) {
            const uint8_t *e = buf + i;
            if (u32(e) != 0x06054b50 || u16(e+20) != size - (start + i + 22))
                continue;
            *offset = u32(e+16);
            *count = u16(e+10);
            *end = start + i;
            if (!u32(e+4) && u16(e+8) == *count && *count != 65535 &&
                *count <= r->entries && *offset <= *end && u32(e+12) == *end - *offset)
                return 0;
        }
        stop = start + 21;
    }
    return -1;
}

int zip_read(int fd, unsigned max_entries, uint32_t max_payload, archive_sink_t sink,
             const zip_options_t *options)
{
    reader_t reader = {.fd = fd, .sink = sink, .entries = max_entries, .budget = max_payload};
    reader_t *r = &reader;
    unsigned table, end, count;
    if (archive_start(r) || directory(r, &table, &end, &count))
        return -1;
    unsigned pos = table;
    for (unsigned i = 0; i < count; i++) {
        uint8_t c[46], local[30];
        if (end - pos < sizeof(c) || archive_exact(r->fd, pos, c, sizeof(c)) || u32(c) != 0x02014b50)
            return -1;
        unsigned flags = u16(c+8), method = u16(c+10), n = u16(c+28);
        unsigned packed = u32(c+20), size = u32(c+24), at = u32(c+42);
        unsigned record = sizeof(c) + n + u16(c+30) + u16(c+32);
        if (record > end - pos || !n || n >= sizeof(r->name) || u16(c+34) ||
            (flags & ~0x80fu) || size > r->budget ||
            size == UINT32_MAX || at > table || table - at < sizeof(local) ||
            archive_exact(r->fd, pos + sizeof(c), r->name, n) || archive_exact(r->fd, at, local, sizeof(local)))
            return -1;
        unsigned extra = pos + sizeof(c) + n;
        pos += record;
        int dir = r->name[n-1] == '/';
        unsigned type = u16(c+40) & 0170000;
        if ((type && type != (dir ? 0040000u : 0100000u)) ||
            u32(local) != 0x04034b50 || u16(local+6) != flags || u16(local+8) != method ||
            u16(local+26) != n || (!(flags & 8) && memcmp(c+16, local+14, 12)))
            return -1;
        at += sizeof(local);
        unsigned fields = n + u16(local+28);
        uint8_t *name = r->zip.scratch;
        if (fields > table - at || archive_exact(r->fd, at, name, n) || memcmp(name, r->name, n))
            return -1;
        cipher_t cipher = {.aes = method == 99};
        if (cipher.aes) {
            int inner = aes_method(fd, extra, u16(c + 30));
            if (!(flags & 1) || u32(c + 16) || inner < 0 ||
                inner != aes_method(fd, at + n, u16(local + 28)))
                return -1;
            method = inner;
        }
        if (!zip_version(method))
            return -1;
        at += fields;
        if (packed > table - at)
            return -1;
        if (flags & 8) {
            unsigned desc = at + packed;
            uint8_t d[16];
            if (table - desc < 12 || archive_exact(r->fd, desc, d, 12))
                return -1;
            if (memcmp(d, c+16, 12) && (u32(d) != 0x08074b50 || table - desc < 16 ||
                archive_exact(r->fd, desc + 12, d+12, 4) || memcmp(d+4, c+16, 12)))
                return -1;
        }
        r->offset = at;
        r->remaining = packed;
        r->zip.size = r->zip.crc = 0;
        int rc = payload(r, c, n, dir, method, options ? options->password : NULL, &cipher);
        ciel_secret_clear(&cipher, sizeof(cipher));
        if (rc)
            return rc;
    }
    return pos == end ? 0 : -1;
}

int ciel_zip_read(int fd, unsigned entries, uint32_t limit, archive_sink_t sink)
{
    return zip_read(fd, entries, limit, sink, NULL) ? -1 : 0;
}
