#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
enum { CIEL_RAW, CIEL_ZLIB, CIEL_GZIP };
/* Read returns bytes, zero for EOF, negative on error. Write returns zero
 * on success. Discard streamed output if the final result is nonzero. */
typedef struct {
    void *ctx;
    int (*read)(void *, void *, unsigned);
    int (*write)(void *, const void *, unsigned);
} ciel_filter_t;
int ciel_inflate(ciel_filter_t filter, int format, uint32_t output_limit);
int ciel_deflate(ciel_filter_t filter, int format);
uint32_t ciel_crc32(uint32_t previous, const void *data, unsigned size);
#ifdef __cplusplus
}
#endif
