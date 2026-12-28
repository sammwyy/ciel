#include <lzma.h>
#include "../codec_internal.h"
#include "../../third_party/xz/liblzma/api/lzma.h"

static void *allocate(void *ctx, size_t n, size_t size)
{
    return !size || n > SIZE_MAX / size ? NULL : quota_alloc(ctx, n * size);
}

static int step(void *ctx, buffers_t *b)
{
    lzma_stream *s = ctx;
    s->next_in = b->in + b->pos;
    s->avail_in = b->end - b->pos;
    s->next_out = b->out;
    s->avail_out = sizeof(b->out);
    lzma_ret rc = lzma_code(s, b->eof ? LZMA_FINISH : LZMA_RUN);
    b->pos = b->end - s->avail_in;
    b->produced = sizeof(b->out) - s->avail_out;
    return rc == LZMA_STREAM_END ? 1 : rc == LZMA_OK ? 0 : -1;
}

static int run(codec_stream_t io, int encode, int xz, uint32_t limit, unsigned history)
{
    if (!history)
        history = CODEC_WINDOW;
    if (history < 4096 || history > 16 * CODEC_WINDOW)
        return -1;
    quota_t q = {encode ? 1536 * 1024 : history + 128 * 1024, history & ~15u};
    lzma_allocator allocator = {allocate, quota_free, &q};
    lzma_stream s = LZMA_STREAM_INIT;
    s.allocator = &allocator;
    lzma_ret rc;
    if (encode) {
        lzma_options_lzma opts = {0};
        lzma_lzma_preset(&opts, 0);
        opts.dict_size = 65536;
        lzma_filter filters[] = {{LZMA_FILTER_LZMA2, &opts}, {LZMA_VLI_UNKNOWN, NULL}};
        rc = xz ? lzma_stream_encoder(&s, filters, LZMA_CHECK_CRC64) : lzma_alone_encoder(&s, &opts);
    } else {
        rc = xz ? lzma_stream_decoder(&s, UINT64_MAX, LZMA_CONCATENATED | LZMA_TELL_UNSUPPORTED_CHECK)
                : lzma_alone_decoder(&s, UINT64_MAX);
    }
    int result = rc == LZMA_OK ? pump(io, limit, &s, step) : -1;
    lzma_end(&s);
    return result;
}

int lzma_compress(codec_stream_t io) { return run(io, 1, 0, UINT32_MAX, 0); }
int xz_compress(codec_stream_t io) { return run(io, 1, 1, UINT32_MAX, 0); }
int lzma_decompress(codec_stream_t io, uint32_t limit, unsigned history)
{
    return run(io, 0, 0, limit, history);
}
int xz_decompress(codec_stream_t io, uint32_t limit, unsigned history)
{
    return run(io, 0, 1, limit, history);
}
