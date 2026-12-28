#include <bzip2.h>
#include "../codec_internal.h"
#include "../../third_party/bzip2/bzlib.h"

void bz_internal_error(int code)
{
    (void)code;
    abort();
}

static void *allocate(void *ctx, int count, int size)
{
    if (size <= 0 || count <= 0 || (unsigned)count > SIZE_MAX / (unsigned)size)
        return NULL;
    return quota_alloc(ctx, (size_t)count * size);
}

typedef struct {
    bz_stream stream;
    int encode;
} state_t;

static int step(void *ctx, buffers_t *b)
{
    state_t *s = ctx;
    bz_stream *z = &s->stream;
    z->next_in = (char *)b->in + b->pos;
    z->avail_in = b->end - b->pos;
    z->next_out = (char *)b->out;
    z->avail_out = sizeof(b->out);
    int rc = s->encode ? BZ2_bzCompress(z, b->eof ? BZ_FINISH : BZ_RUN) : BZ2_bzDecompress(z);
    b->pos = b->end - z->avail_in;
    b->produced = sizeof(b->out) - z->avail_out;
    return rc < 0 ? -1 : rc == BZ_STREAM_END;
}

int bzip2_compress(codec_stream_t io, unsigned level)
{
    if (level > 9)
        return -1;
    if (!level)
        level = 1;
    quota_t q = {level * 800000 + 384 * 1024, 0};
    state_t s = {.stream = {.opaque = &q, .bzalloc = allocate, .bzfree = quota_free}, .encode = 1};
    if (BZ2_bzCompressInit(&s.stream, level, 0, 30) != BZ_OK)
        return -1;
    int rc = pump(io, UINT32_MAX, &s, step);
    BZ2_bzCompressEnd(&s.stream);
    return rc;
}

int bzip2_decompress(codec_stream_t io, uint32_t limit, unsigned workspace)
{
    quota_t q = {workspace ? workspace : 2560 * 1024, 0};
    state_t s = {.stream = {.opaque = &q, .bzalloc = allocate, .bzfree = quota_free}};
    if (BZ2_bzDecompressInit(&s.stream, 0, 1) != BZ_OK)
        return -1;
    int rc = pump(io, limit, &s, step);
    BZ2_bzDecompressEnd(&s.stream);
    return rc;
}
