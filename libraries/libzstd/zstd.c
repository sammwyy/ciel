#include <zstd.h>
#include "../codec_internal.h"
#define ZSTD_STATIC_LINKING_ONLY
#include "../../third_party/zstd/zstd.h"

typedef struct {
    ZSTD_CCtx *encoder;
    ZSTD_DCtx *decoder;
    int frame_end;
} state_t;

static int step(void *ctx, buffers_t *b)
{
    state_t *s = ctx;
    ZSTD_inBuffer in = {b->in, b->end, b->pos};
    ZSTD_outBuffer out = {b->out, sizeof(b->out), 0};
    size_t rc;
    if (s->encoder) {
        rc = ZSTD_compressStream2(s->encoder, &out, &in, b->eof ? ZSTD_e_end : ZSTD_e_continue);
    } else if (b->eof && s->frame_end) {
        rc = 0;
    } else {
        rc = ZSTD_decompressStream(s->decoder, &out, &in);
        s->frame_end = !rc;
    }
    b->pos = in.pos;
    b->produced = out.pos;
    return ZSTD_isError(rc) ? -1 : b->eof && !rc;
}

int zstd_compress(codec_stream_t io, int checksum)
{
    quota_t q = {768 * 1024, 0};
    ZSTD_customMem mem = {quota_alloc, quota_free, &q};
    ZSTD_CCtx *c = ZSTD_createCCtx_advanced(mem);
    int rc = -1;
    if (c && !ZSTD_isError(ZSTD_CCtx_setParameter(c, ZSTD_c_compressionLevel, 1)) &&
        !ZSTD_isError(ZSTD_CCtx_setParameter(c, ZSTD_c_windowLog, 16)) &&
        !ZSTD_isError(ZSTD_CCtx_setParameter(c, ZSTD_c_hashLog, 14)) &&
        !ZSTD_isError(ZSTD_CCtx_setParameter(c, ZSTD_c_checksumFlag, !!checksum)))
        rc = pump(io, UINT32_MAX, &(state_t){.encoder = c}, step);
    ZSTD_freeCCtx(c);
    return rc;
}

int zstd_decompress(codec_stream_t io, uint32_t limit, unsigned window)
{
    if (!window)
        window = CODEC_WINDOW;
    if (window > 16 * CODEC_WINDOW)
        return -1;
    quota_t q = {window + 512 * 1024, 0};
    ZSTD_customMem mem = {quota_alloc, quota_free, &q};
    ZSTD_DCtx *d = ZSTD_createDCtx_advanced(mem);
    int rc = -1;
    if (d && !ZSTD_isError(ZSTD_DCtx_setMaxWindowSize(d, window)))
        rc = pump(io, limit, &(state_t){.decoder = d}, step);
    ZSTD_freeDCtx(d);
    return rc;
}
