#include "internal.h"
#include <zip.h>

static unsigned u16(const uint8_t *p) { return p[0] | p[1] << 8; }
static unsigned u32(const uint8_t *p) { return u16(p) | u16(p+2) << 16; }

static int zip_data(void *ctx, const void *data, unsigned n)
{
    reader_t *r = ctx;
    r->zip.crc = ciel_crc32(r->zip.crc, data, n);
    r->zip.size += n;
    return r->sink.data(r->sink.ctx, data, n);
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

int ciel_zip_read(int fd, unsigned max_entries, uint32_t max_payload, ciel_archive_sink_t sink)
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
            (method != 0 && method != 8) || (flags & ~0x80eu) || (!method && packed != size) ||
            size == UINT32_MAX || at > table || table - at < sizeof(local) ||
            archive_exact(r->fd, pos + sizeof(c), r->name, n) || archive_exact(r->fd, at, local, sizeof(local)))
            return -1;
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
        if (archive_entry(r, n, size, dir) || archive_transfer(r, zip_data, method ? CIEL_RAW : -1, size) ||
            r->zip.size != size || r->zip.crc != u32(c+16))
            return -1;
    }
    return pos == end ? 0 : -1;
}
