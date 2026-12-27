#include <ciel/text.h>

size_t ciel_utf8_decode(const void *data, size_t available, uint32_t *scalar)
{
    const uint8_t *p = data;
    if (!available)
        return 0;
    if (*p < 128) {
        *scalar = *p;
        return 1;
    }
    *scalar = 0xfffd;
    if (*p < 0xc2 || *p > 0xf4)
        return 1;
    unsigned n = *p < 0xe0 ? 2 : *p < 0xf0 ? 3 : 4;
    if (n > available)
        return 1;
    uint32_t ch = *p & (0x7f >> n);
    for (unsigned i = 1; i < n; i++) {
        if ((p[i] & 0xc0) != 0x80)
            return 1;
        ch = ch << 6 | (p[i] & 63);
    }
    if ((n == 3 && ch < 0x800) || (n == 4 && ch < 0x10000) ||
        (ch >= 0xd800 && ch <= 0xdfff) || ch > 0x10ffff)
        return 1;
    *scalar = ch;
    return n;
}

unsigned ciel_utf8_feed(ciel_utf8_stream_t *s, uint8_t byte, uint32_t out[2])
{
    unsigned n = 0;
    if (s->used && (byte & 0xc0) != 0x80) {
        out[n++] = 0xfffd;
        s->used = 0;
    }
    if (!s->used && (byte < 0xc2 || byte > 0xf4)) {
        out[n++] = byte < 128 ? byte : 0xfffd;
        return n;
    }
    s->bytes[s->used++] = byte;
    unsigned need = s->bytes[0] < 0xe0 ? 2 : s->bytes[0] < 0xf0 ? 3 : 4;
    if (s->used == need) {
        ciel_utf8_decode(s->bytes, need, out + n++);
        s->used = 0;
    }
    return n;
}

size_t ciel_utf8_encode(uint32_t ch, char out[4])
{
    if (ch > 0x10ffff || (ch >= 0xd800 && ch <= 0xdfff))
        return 0;
    if (ch < 128) {
        out[0] = ch;
        return 1;
    }
    unsigned n = ch < 0x800 ? 2 : ch < 0x10000 ? 3 : 4;
    for (unsigned i = n - 1; i; i--) {
        out[i] = 0x80 | (ch & 63);
        ch >>= 6;
    }
    out[0] = (0xff << (8 - n)) | ch;
    return n;
}

size_t ciel_utf8_prev(const char *s, size_t at)
{
    if (!at)
        return 0;
    size_t i = at - 1;
    while (i && at - i < 4 && (s[i] & 0xc0) == 0x80)
        i--;
    uint32_t ch;
    return ciel_utf8_decode(s + i, at - i, &ch) == at - i ? i : at - 1;
}

size_t ciel_utf8_offset(const char *s, size_t n, size_t cells)
{
    size_t at = 0;
    uint32_t ch;
    while (at < n && cells--)
        at += ciel_utf8_decode(s + at, n - at, &ch);
    return at;
}

size_t ciel_utf8_cells(const char *s, size_t n)
{
    size_t count = 0;
    uint32_t ch;
    for (size_t at = 0; at < n; count++)
        at += ciel_utf8_decode(s + at, n - at, &ch);
    return count;
}
