#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
typedef int (*ciel_jpeg_read_fn)(void *context, void *dst, unsigned count);

/* Read baseline JPEG dimensions using a 6 KiB workspace without decoding MCUs. */
int ciel_jpeg_probe(ciel_jpeg_read_fn read, void *context,
                    unsigned *width, unsigned *height, unsigned budget);

/* Decode a baseline JPEG up to 4096x4096 with a 6 KiB workspace, fitting
 * MCU tiles into max_width x max_height and capacity ARGB pixels. */
int ciel_jpeg_fit(ciel_jpeg_read_fn read, void *context, uint32_t *pixels,
                  unsigned capacity, unsigned max_width, unsigned max_height,
                  unsigned *width, unsigned *height, unsigned budget);

/* Decode a baseline JPEG at native resolution into pixels. */
int ciel_jpeg_decode(ciel_jpeg_read_fn read, void *context, uint32_t *pixels,
                     unsigned capacity, unsigned *width, unsigned *height);
#ifdef __cplusplus
}
#endif
