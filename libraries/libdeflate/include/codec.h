#pragma once
#include <stdint.h>

/* Short reads are allowed; zero means EOF and negative means failure.
 * Write must accept the entire block or return nonzero. Limits are in
 * bytes. Discard the output if the final result isn't zero. */
typedef struct {
    void *ctx;
    int (*read)(void *, void *, unsigned);
    int (*write)(void *, const void *, unsigned);
} codec_stream_t;

enum { CODEC_WINDOW = 1024 * 1024 };
