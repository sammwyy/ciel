#pragma once

#include <ciel/text.h>
#include <stdint.h>
#include <string.h>

/* Win32 WCHAR is always UTF-16, even when the host wchar_t is 32 bits. */
typedef uint16_t wide_t;

static inline unsigned wide_length(const wide_t *s)
{
    unsigned n = 0;
    while (s[n])
        n++;
    return n;
}

static inline int to_utf8(const wide_t *in, unsigned count, char *out, int capacity)
{
    unsigned n = 0;
    for (unsigned i = 0; i < count; i++) {
        unsigned ch = in[i];
        if (ch >= 0xd800 && ch < 0xe000) {
            if (ch >= 0xdc00 || i + 1 == count || in[i+1] < 0xdc00 || in[i+1] >= 0xe000)
                return 0;
            ch = 0x10000 + ((ch - 0xd800) << 10) + in[++i] - 0xdc00;
        }
        char buf[4];
        unsigned bytes = ciel_utf8_encode(ch, buf);
        if (n > INT32_MAX - bytes)
            return 0;
        if (capacity) {
            if (!out || n + bytes > (unsigned)capacity)
                return 0;
            memcpy(out + n, buf, bytes);
        }
        n += bytes;
    }
    return n;
}

static inline int from_utf8(const char *in, unsigned count, wide_t *out, int capacity)
{
    int n = 0;
    while (count) {
        uint32_t ch;
        unsigned bytes = ciel_utf8_decode(in, count, &ch);
        if (bytes == 1 && ch == 0xfffd)
            return 0;
        if (capacity && (!out || capacity - n < 1 + (ch >= 65536)))
            return 0;
        if (ch >= 65536) {
            ch -= 65536;
            if (capacity)
                out[n] = 0xd800 + (ch >> 10);
            n++;
            ch = 0xdc00 + (ch & 1023);
        }
        if (capacity)
            out[n] = ch;
        n++;
        in += bytes;
        count -= bytes;
    }
    return n;
}

static inline int narrow(const wide_t *in, char *out, unsigned capacity)
{
    return in && to_utf8(in, wide_length(in) + 1, out, capacity);
}
