#ifndef CIEL_R3_STRING_H
#define CIEL_R3_STRING_H

#include <string.h>
#include <stddef.h>

size_t r3_strlcpy(char *dst, const char *src, size_t size);
size_t r3_strlcat(char *dst, const char *src, size_t size);
int    r3_strcasecmp(const char *a, const char *b);
int    r3_strncasecmp(const char *a, const char *b, size_t n);

#define strlcpy     r3_strlcpy
#define strlcat     r3_strlcat
#define strcasecmp  r3_strcasecmp
#define strncasecmp r3_strncasecmp

#endif
