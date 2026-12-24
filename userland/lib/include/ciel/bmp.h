#ifndef CIEL_USER_BMP_H
#define CIEL_USER_BMP_H

#include <stdint.h>

typedef int (*ciel_bmp_reader_t)(void *context, void *buffer, unsigned count);

/* Returns zero on success. The reader is positioned at the start of a BMP. */
int ciel_bmp_decode(ciel_bmp_reader_t read, void *context,
                     uint32_t *pixels, unsigned capacity,
                     unsigned *width, unsigned *height);

#endif
