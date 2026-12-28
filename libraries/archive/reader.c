#include "internal.h"
#include <bzip2.h>
#include <lzma.h>
#include <zstd.h>

int archive_start(reader_t *r)
{
    struct stat st;
    if (!r->sink.entry || !r->sink.data || fstat(r->fd, &st) || !S_ISREG(st.st_mode) ||
        st.st_size < 0 || st.st_size > UINT32_MAX)
        return -1;
    r->remaining = st.st_size;
    return 0;
}

int archive_exact(int fd, uint32_t at, void *dst, unsigned n)
{
    uint8_t *p = dst;
    while (n) {
        ssize_t got = pread(fd, p, n, at);
        if (got <= 0)
            return -1;
        at += got;
        p += got;
        n -= got;
    }
    return 0;
}

int archive_pull(void *ctx, void *dst, unsigned n)
{
    reader_t *r = ctx;
    if (n > r->remaining)
        n = r->remaining;
    if (archive_exact(r->fd, r->offset, dst, n))
        return -1;
    r->remaining -= n;
    r->offset += n;
    return n;
}

int archive_detect(int fd)
{
    uint8_t h[6];
    ssize_t n = pread(fd, h, sizeof(h), 0);
    if (n >= 2 && h[0] == 31 && h[1] == 139)
        return ARCHIVE_GZIP;
    if (n >= 3 && !memcmp(h, "BZh", 3))
        return ARCHIVE_BZIP2;
    if (n >= 6 && !memcmp(h, "\xfd" "7zXZ\0", 6))
        return ARCHIVE_XZ;
    if (n >= 4 && (!memcmp(h, "\x28\xb5\x2f\xfd", 4) ||
        ((h[0] & 0xf0) == 0x50 && !memcmp(h + 1, "\x2a\x4d\x18", 3))))
        return ARCHIVE_ZSTD;
    return n < 0 ? -1 : ARCHIVE_NONE;
}

static int copy(codec_stream_t io, unsigned limit)
{
    uint8_t buf[1024];
    if (!io.read || !io.write)
        return -1;
    for (;;) {
        int n = io.read(io.ctx, buf, sizeof(buf));
        if (!n)
            return 0;
        if ((unsigned)n > sizeof(buf) || (unsigned)n > limit || io.write(io.ctx, buf, n))
            return -1;
        limit -= n;
    }
}

int archive_decompress(codec_stream_t io, int compression, uint32_t limit)
{
    switch (compression) {
    case ARCHIVE_NONE: return copy(io, limit);
    case ARCHIVE_GZIP: return deflate_decode(io, DEFLATE_GZIP, limit);
    case ARCHIVE_BZIP2: return bzip2_decompress(io, limit, 0);
    case ARCHIVE_XZ: return xz_decompress(io, limit, 0);
    case ARCHIVE_ZSTD: return zstd_decompress(io, limit, 0);
    case ARCHIVE_LZMA: return lzma_decompress(io, limit, 0);
    default: return -1;
    }
}

int archive_compress(codec_stream_t io, int compression)
{
    switch (compression) {
    case ARCHIVE_NONE: return copy(io, UINT32_MAX);
    case ARCHIVE_GZIP: return deflate_encode(io, DEFLATE_GZIP);
    case ARCHIVE_BZIP2: return bzip2_compress(io, 1);
    case ARCHIVE_XZ: return xz_compress(io);
    case ARCHIVE_ZSTD: return zstd_compress(io, 1);
    case ARCHIVE_LZMA: return lzma_compress(io);
    default: return -1;
    }
}

int archive_write_exact(int fd, uint32_t at, const void *src, unsigned n)
{
    if (at > UINT32_MAX - n)
        return -1;
    const uint8_t *p = src;
    while (n) {
        ssize_t put = pwrite(fd, p, n, at);
        if (put <= 0)
            return -1;
        at += (uint32_t)put;
        p += put;
        n -= (unsigned)put;
    }
    return 0;
}

int archive_valid_path(char *name, unsigned n, int dir)
{
    if (dir && n && name[n - 1] == '/')
        n--;
    if (!n || n >= CIEL_PATH_MAX)
        return -1;
    name[n] = 0;
    unsigned start = 0;
    for (unsigned i = 0; i <= n; i++) {
        unsigned char c = (unsigned char)name[i];
        if (i < n && c != '/') {
            if (c < 32 || c == 127 || c == '\\' || c == ':')
                return -1;
            continue;
        }
        unsigned len = i - start;
        if (!len || len >= CIEL_NAME_MAX || (len == 1 && name[start] == '.') ||
            (len == 2 && !memcmp(name + start, "..", 2)))
            return -1;
        start = i + 1;
    }
    return (int)n;
}

int archive_entry(reader_t *r, unsigned n, unsigned size, int dir)
{
    if (!r->entries || size > r->budget || (dir && size) ||
        archive_valid_path(r->name, n, dir) < 0)
        return -1;
    r->entries--;
    r->budget -= size;
    return r->sink.entry(r->sink.ctx, r->name, size, dir);
}
