#pragma once
#include <stddef.h>
#include <stdint.h>

typedef unsigned wint_t;
typedef struct { unsigned char bytes[3], used; } mbstate_t;
#define WEOF ((wint_t)-1)

#ifdef __cplusplus
extern "C" {
#endif
int mbsinit(const mbstate_t *state);
size_t mbrtowc(wchar_t *wc, const char *s, size_t n, mbstate_t *state);
size_t mbrlen(const char *s, size_t n, mbstate_t *state);
size_t wcrtomb(char *s, wchar_t wc, mbstate_t *state);
size_t mbsrtowcs(wchar_t *dst, const char **src, size_t n, mbstate_t *state);
size_t wcsrtombs(char *dst, const wchar_t **src, size_t n, mbstate_t *state);
size_t wcslen(const wchar_t *s);
int wcscmp(const wchar_t *a, const wchar_t *b);
wchar_t *wcscpy(wchar_t *dst, const wchar_t *src);
wchar_t *wcschr(const wchar_t *s, wchar_t c);
int wcwidth(wchar_t wc);
int wcswidth(const wchar_t *s, size_t n);
#ifdef __cplusplus
}
#endif
