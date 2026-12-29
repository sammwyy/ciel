#include "internal.h"
#include <bzip2.h>
#include <lzma.h>
#include <zstd.h>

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
