#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <ciel/text.h>
#include "internal.h"

_Static_assert((CIEL_TLS_MB_WORD + 3) * sizeof(uintptr_t) <= CIEL_TLS_TCB_BYTES, "TCB overflow");

static mbstate_t *implicit(unsigned i)
{
    return (mbstate_t *)(__tcb() + CIEL_TLS_MB_WORD + i);
}

int mbsinit(const mbstate_t *state) { return !state || !state->used; }

size_t mbrtowc(wchar_t *wc, const char *s, size_t n, mbstate_t *state)
{
    if (!state)
        state = implicit(0);
    if (!s) {
        wc = NULL;
        s = "";
        n = 1;
    }
    if (!n)
        return (size_t)-2;
    unsigned char bytes[4];
    unsigned used = state->used, old = used;
    if (used > 3)
        goto invalid;
    if (used)
        memcpy(bytes, state->bytes, used);
    else {
        bytes[used++] = (unsigned char)*s++;
        n--;
    }
    unsigned first = bytes[0];
    if (first >= 128 && (first < 0xc2 || first > 0xf4))
        goto invalid;
    unsigned need = first < 128 ? 1 : first < 0xe0 ? 2 : first < 0xf0 ? 3 : 4;
    while (used < need) {
        if (!n) {
            memcpy(state->bytes, bytes, used);
            state->used = used;
            return (size_t)-2;
        }
        unsigned char b = *s++;
        n--;
        if ((b & 0xc0) != 0x80 ||
            (used == 1 && ((first == 0xe0 && b < 0xa0) || (first == 0xed && b >= 0xa0) ||
                           (first == 0xf0 && b < 0x90) || (first == 0xf4 && b >= 0x90))))
            goto invalid;
        bytes[used++] = b;
    }
    uint32_t scalar;
    if (ciel_utf8_decode(bytes, used, &scalar) != used)
        goto invalid;
    state->used = 0;
    if (wc)
        *wc = scalar;
    return scalar ? used - old : 0;
invalid:
    state->used = 0;
    errno = EILSEQ;
    return (size_t)-1;
}

size_t mbrlen(const char *s, size_t n, mbstate_t *state)
{
    return mbrtowc(NULL, s, n, state ? state : implicit(1));
}

size_t wcrtomb(char *s, wchar_t wc, mbstate_t *state)
{
    if (state)
        state->used = 0;
    if (!s)
        return 1;
    size_t n = ciel_utf8_encode(wc, s);
    if (n)
        return n;
    errno = EILSEQ;
    return (size_t)-1;
}

size_t mbsrtowcs(wchar_t *dst, const char **src, size_t n, mbstate_t *state)
{
    if (!state)
        state = implicit(2);
    mbstate_t saved = *state;
    const char *p = *src;
    size_t count = 0;
    while (!dst || count < n) {
        wchar_t wc;
        size_t len = mbrtowc(&wc, p, 4, dst ? state : &saved);
        if (len == (size_t)-1)
            return len;
        if (dst) {
            dst[count] = wc;
            *src = len ? p + len : NULL;
        }
        if (!len)
            break;
        p += len;
        count++;
    }
    return count;
}

size_t wcsrtombs(char *dst, const wchar_t **src, size_t n, mbstate_t *state)
{
    size_t count = 0;
    for (const wchar_t *p = *src; !dst || count < n; p++) {
        char buf[4];
        size_t len = wcrtomb(buf, *p, dst ? state : NULL);
        if (len == (size_t)-1)
            return len;
        if (dst) {
            if (len > n - count)
                break;
            memcpy(dst + count, buf, len);
            *src = *p ? p + 1 : NULL;
        }
        if (!*p)
            break;
        count += len;
    }
    return count;
}

size_t mbstowcs(wchar_t *dst, const char *s, size_t n)
{
    mbstate_t state = {0};
    return mbsrtowcs(dst, &s, n, &state);
}

size_t wcstombs(char *dst, const wchar_t *s, size_t n)
{
    return wcsrtombs(dst, &s, n, NULL);
}

int mbtowc(wchar_t *wc, const char *s, size_t n)
{
    mbstate_t state = {0};
    int len = mbrtowc(wc, s, n, &state);
    if (len == -2)
        errno = EILSEQ;
    return len < 0 ? -1 : len;
}

int mblen(const char *s, size_t n) { return mbtowc(NULL, s, n); }
int wctomb(char *s, wchar_t wc) { return s ? (int)wcrtomb(s, wc, NULL) : 0; }
size_t wcslen(const wchar_t *s)
{
    const wchar_t *end = s;
    while (*end)
        end++;
    return end - s;
}
int wcscmp(const wchar_t *a, const wchar_t *b)
{
    while (*a && *a == *b)
        a++, b++;
    return (*a > *b) - (*a < *b);
}
wchar_t *wcscpy(wchar_t *dst, const wchar_t *src)
{
    return memcpy(dst, src, (wcslen(src) + 1) * sizeof(*dst));
}
wchar_t *wcschr(const wchar_t *s, wchar_t c)
{
    while (*s && *s != c)
        s++;
    return *s == c ? (wchar_t *)s : NULL;
}

/* Common terminal widths, not grapheme shaping. */
int wcwidth(wchar_t c)
{
    if (!c)
        return 0;
    if (c < 32 || (c >= 127 && c < 160) || (c >= 0xd800 && c <= 0xdfff) || c > 0x10ffff)
        return -1;
    if ((c >= 0x300 && c <= 0x36f) || (c >= 0x200b && c <= 0x200f) ||
        (c >= 0xfe00 && c <= 0xfe0f) || c == 0xfeff)
        return 0;
    if ((c >= 0x1100 && c <= 0x115f) || (c >= 0x2e80 && c <= 0xa4cf) ||
        (c >= 0xac00 && c <= 0xd7a3) || (c >= 0xf900 && c <= 0xfaff) ||
        (c >= 0xff01 && c <= 0xff60) || (c >= 0x1f300 && c <= 0x1faff) ||
        (c >= 0x20000 && c <= 0x3fffd))
        return 2;
    return 1;
}

int wcswidth(const wchar_t *s, size_t n)
{
    int total = 0;
    while (n-- && *s) {
        int width = wcwidth(*s++);
        if (width < 0 || total > INT_MAX - width)
            return -1;
        total += width;
    }
    return total;
}
