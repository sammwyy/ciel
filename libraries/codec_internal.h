#pragma once
#include <codec.h>
#include <stdlib.h>

/* All workspaces, including the provider's own context, share a budget. */
typedef struct {
    size_t remaining, history;
} quota_t;

static inline void *quota_alloc(void *opaque, size_t bytes)
{
    quota_t *q = opaque;
    if (q->remaining < 16 || bytes > q->remaining - 16)
        return NULL;
    size_t *base = malloc(bytes + 16);
    if (!base)
        return NULL;
    *base = bytes + 16;
    q->remaining -= *base;
    return (char *)base + 16;
}

static inline void quota_free(void *opaque, void *p)
{
    quota_t *q = opaque;
    if (p) {
        size_t *base = (void *)((char *)p - 16);
        q->remaining += *base;
        free(base);
    }
}

typedef struct {
    unsigned char in[2048], out[2048];
    unsigned pos, end, produced;
    int eof;
} buffers_t;

/* step consumes in[pos..end), fills out, and returns -1/error, 0/more,
 * 1/finished. Reject trailing data, stalled decoders and truncated input. */
static inline int pump(codec_stream_t io, uint32_t limit, void *state,
                       int (*step)(void *, buffers_t *))
{
    if (!io.read || !io.write)
        return -1;
    buffers_t b = {0};
    for (;;) {
        if (b.pos == b.end && !b.eof) {
            int n = io.read(io.ctx, b.in, sizeof(b.in));
            if ((unsigned)n > sizeof(b.in))
                return -1;
            b.eof = !n;
            b.end = n;
            b.pos = 0;
        }
        unsigned start = b.pos;
        int rc = step(state, &b);
        if (rc < 0 || b.produced > limit ||
            (b.produced && io.write(io.ctx, b.out, b.produced)))
            return -1;
        limit -= b.produced;
        if (rc)
            return b.pos == b.end && (b.eof || !io.read(io.ctx, b.in, 1)) ? 0 : -1;
        if (!b.produced && b.pos == start)
            return -1;
    }
}
