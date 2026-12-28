#include "zip_internal.h"
#include <stdlib.h>

typedef struct {
    archive_source_t src;
    int fd;
    uint32_t offset, raw_left, packed, crc;
    zip_aes_t *aes;
} zip_writer_t;

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static int zip_emit(zip_writer_t *w, const void *src, unsigned n)
{
    if (archive_write_exact(w->fd, w->offset, src, n))
        return -1;
    w->offset += n;
    return 0;
}

static int zip_pull(void *ctx, void *dst, unsigned count)
{
    zip_writer_t *w = ctx;
    if (!w->raw_left)
        return 0;
    if (count > w->raw_left)
        count = w->raw_left;
    int got = w->src.read(w->src.ctx, dst, count);
    if (got <= 0 || (unsigned)got > count)
        return -1;
    if (!w->aes)
        w->crc = deflate_crc32(w->crc, dst, (unsigned)got);
    w->raw_left -= (uint32_t)got;
    return got;
}

static int zip_push(void *ctx, const void *src, unsigned n)
{
    zip_writer_t *w = ctx;
    w->packed += n;
    if (!w->aes)
        return zip_emit(w, src, n);
    uint8_t buf[1024];
    const uint8_t *p = src;
    while (n) {
        unsigned take = n < sizeof(buf) ? n : sizeof(buf);
        memcpy(buf, p, take);
        aes256_ctr_update(&w->aes->ctr, buf, take);
        hmac_sha1_update(&w->aes->mac, buf, take);
        if (zip_emit(w, buf, take))
            return -1;
        p += take;
        n -= take;
    }
    return 0;
}

static int payload(zip_writer_t *w, const char *password, unsigned method, unsigned size)
{
    uint8_t header[18];
    if (password) {
        int rc = zip_aes_init(w->aes, password, header, 1);
        if (rc || zip_emit(w, header, 18))
            return rc ? rc : -1;
    }
    if (zip_codec((codec_stream_t){w, zip_pull, zip_push}, method, 1, size, 1) || w->raw_left)
        return -1;
    if (password) {
        uint8_t tag[20];
        hmac_sha1_finish(&w->aes->mac, tag);
        w->packed += 28;
        int rc = zip_emit(w, tag, 10);
        ciel_secret_clear(tag, sizeof(tag));
        return rc;
    }
    return 0;
}

static int cd_append(uint8_t **cd, size_t *used, size_t *cap, const void *src, size_t n)
{
    if (n > 256 * 1024 - *used)
        return -1;
    if (*used + n > *cap) {
        size_t next = *cap ? *cap * 2 : 512;
        while (next < *used + n)
            next *= 2;
        uint8_t *grown = realloc(*cd, next);
        if (!grown)
            return -1;
        *cd = grown;
        *cap = next;
    }
    memcpy(*cd + *used, src, n);
    *used += n;
    return 0;
}

int zip_write(int fd, const zip_options_t *options, archive_source_t source)
{
    int compression = options ? options->method : ZIP_DEFLATE;
    if (!zip_version(compression))
        return -1;
    struct stat st;
    if (!source.next || !source.read || fstat(fd, &st) || !S_ISREG(st.st_mode))
        return -1;
    zip_writer_t w = {.src = source, .fd = fd};
    uint8_t *cd = NULL;
    size_t cd_used = 0, cd_cap = 0;
    unsigned count = 0;
    int rc = 0;
    for (;;) {
        char path[CIEL_PATH_MAX];
        uint32_t size = 0;
        int dir = 0;
        int step = source.next(source.ctx, path, sizeof(path), &size, &dir);
        if (step < 0) {
            rc = -1;
            break;
        }
        if (!step)
            break;
        if (count >= 65535 || (dir && size)) {
            rc = -1;
            break;
        }
        size_t raw_len = strnlen(path, CIEL_PATH_MAX);
        if (raw_len >= CIEL_PATH_MAX) {
            rc = -1;
            break;
        }
        int n = archive_valid_path(path, (unsigned)raw_len, dir);
        if (n < 0 || (dir && (unsigned)n + 1 >= CIEL_PATH_MAX)) {
            rc = -1;
            break;
        }
        if (dir) {
            path[n++] = '/';
            path[n] = 0;
        }
        uint32_t local_off = w.offset;
        uint16_t method = dir ? ZIP_STORE : compression;
        const char *password = options && !dir ? options->password : NULL;
        uint8_t extra[11] = {1, 0x99, 7, 0, 2, 0, 'A', 'E', 3};
        put16(extra + 9, method);
        unsigned ext = password ? sizeof(extra) : 0;
        unsigned version = zip_version(method);
        if (password && version < 51)
            version = 51;
        uint8_t local[30] = {'P', 'K', 3, 4};
        put16(local + 4, version);
        put16(local + 6, (password ? 1 : 0) | (method == ZIP_LZMA ? 2 : 0));
        put16(local + 8, password ? 99 : method);
        put16(local + 12, 0x0021);
        put32(local + 22, size);
        put16(local + 26, (uint16_t)n);
        put16(local + 28, ext);
        if (zip_emit(&w, local, sizeof(local)) || zip_emit(&w, path, (unsigned)n) ||
            zip_emit(&w, extra, ext)) {
            rc = -1;
            break;
        }
        w.raw_left = size;
        w.packed = 0;
        w.crc = 0;
        zip_aes_t aes;
        w.aes = password ? &aes : NULL;
        rc = payload(&w, password, method, size);
        ciel_secret_clear(&aes, sizeof(aes));
        if (rc)
            break;
        uint8_t patch[12];
        put32(patch, w.crc);
        put32(patch + 4, w.packed);
        put32(patch + 8, size);
        if (archive_write_exact(fd, local_off + 14, patch, sizeof(patch))) {
            rc = -1;
            break;
        }
        uint8_t entry[46] = {'P', 'K', 1, 2};
        put16(entry + 4, (3u << 8) | version);
        memcpy(entry + 6, local + 4, 26);
        memcpy(entry + 16, patch, sizeof(patch));
        put32(entry + 38, (dir ? 0040755u : 0100644u) << 16);
        put32(entry + 42, local_off);
        if (cd_append(&cd, &cd_used, &cd_cap, entry, sizeof(entry)) ||
            cd_append(&cd, &cd_used, &cd_cap, path, (size_t)n) ||
            cd_append(&cd, &cd_used, &cd_cap, extra, ext)) {
            rc = -1;
            break;
        }
        count++;
    }
    if (!rc) {
        uint32_t cd_off = w.offset;
        uint8_t eocd[22] = {'P', 'K', 5, 6};
        put16(eocd + 8, (uint16_t)count);
        put16(eocd + 10, (uint16_t)count);
        put32(eocd + 12, (uint32_t)cd_used);
        put32(eocd + 16, cd_off);
        if ((cd_used && zip_emit(&w, cd, (unsigned)cd_used)) ||
            zip_emit(&w, eocd, sizeof(eocd)))
            rc = -1;
    }
    free(cd);
    return rc;
}

int ciel_zip_write(int fd, int compress, archive_source_t source)
{
    zip_options_t options = {.method = compress ? ZIP_DEFLATE : ZIP_STORE};
    return zip_write(fd, &options, source);
}
