#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
typedef int (*webp_reader_t)(void *context, void *buffer, unsigned count);

/* Decode a WebP image up to 320x192 (128 KiB compressed) into ARGB pixels. */
int webp_decode(webp_reader_t read, void *context,
                     uint32_t *pixels, unsigned capacity,
                     unsigned *width, unsigned *height);
#ifdef __cplusplus
}
#endif
