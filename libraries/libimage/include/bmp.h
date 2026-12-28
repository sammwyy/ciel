#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
typedef int (*bmp_reader_t)(void *context, void *buffer, unsigned count);

/* Returns zero on success. The reader is positioned at the start of a BMP. */
int bmp_decode(bmp_reader_t read, void *context,
                    uint32_t *pixels, unsigned capacity,
                    unsigned *width, unsigned *height);
#ifdef __cplusplus
}
#endif
