#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
typedef int (*ciel_png_read_fn)(void *context, void *dst, unsigned count);

/* Decode a non-interlaced 8-bit PNG (grayscale, RGB, indexed, gray+alpha
 * or RGBA, with optional tRNS) up to 4096x4096, scaling down into
 * max_width x max_height and capacity ARGB pixels with one source scanline. */
int ciel_png_fit(ciel_png_read_fn read, void *context, uint32_t *pixels,
                 unsigned capacity, unsigned max_width, unsigned max_height,
                 unsigned *width, unsigned *height, unsigned budget);

/* Decode a non-interlaced 8-bit PNG at native resolution into pixels. */
int ciel_png_decode(ciel_png_read_fn read, void *context, uint32_t *pixels,
                    unsigned capacity, unsigned *width, unsigned *height);
#ifdef __cplusplus
}
#endif
