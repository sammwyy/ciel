#ifndef CIEL_LIBC_STRING_H
#define CIEL_LIBC_STRING_H

#include <string.h>
#include <stdint.h>

size_t ciel_strlcpy(char *dst, const char *src, size_t size);
void ciel_u32(char out[11], uint32_t value);

#endif
