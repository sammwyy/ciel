#include <ciel/text.h>
#include "grapheme.h"

#ifdef CIEL_GRAPHEMES
#include "unicode_breaks.h"
#endif

static unsigned cluster_property(uint32_t c)
{
    if (c < 128)
        return c == '\r' ? G_CR : c == '\n' ? G_LF : c < 32 || c == 127 ? G_Control : G_Other;
#ifdef CIEL_GRAPHEMES
    unsigned lo = 0, end = sizeof(clusters) / sizeof(clusters[0]);
    while (lo + 1 < end) {
        unsigned mid = (lo + end) / 2;
        if ((clusters[mid] >> 8) > c)
            end = mid;
        else
            lo = mid;
    }
    return clusters[lo] & 255;
#else
    /* Compact fallback when building without the UCD. */
    if (c == 0x200d) return G_ZWJ;
    if (c - 0x1f1e6 < 26) return G_RI;
    if (c - 0x300 < 112 || c - 0x1ab0 < 80 || c - 0x1dc0 < 64 ||
        c - 0x20d0 < 48 || c - 0xfe00 < 16 || c - 0xfe20 < 16 ||
        c - 0x1f3fb < 5 || c - 0xe0020 < 96 || c - 0xe0100 < 240 ||
        c == 0x200c || c == 0x3099 || c == 0x309a)
        return G_Extend;
    if (c - 0x1100 < 96) return G_L;
    if (c - 0x1160 < 72) return G_V;
    if (c - 0x11a8 < 88) return G_T;
    if (c - 0x1f000 < 0xb00 || c - 0x2600 < 0x200) return PICTURE;
    return c < 160 || c == 0xfffd ? G_Control : G_Other;
#endif
}

int ciel_cluster_feed(ciel_cluster_t *state, uint32_t scalar)
{
    return cluster_step(state, scalar, cluster_property(scalar));
}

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
    while (i && ((uint8_t)s[i] >= 128 || (uint8_t)s[i-1] >= 128 ||
                 (s[i] == '\n' && s[i-1] == '\r')))
        --i;
    size_t last = i;
    while (i < at) {
        last = i;
        i += ciel_utf8_offset(s + i, at - i, 1);
    }
    return last;
}

size_t ciel_utf8_offset(const char *s, size_t n, size_t cells)
{
    size_t at = 0;
    uint32_t ch;
    ciel_cluster_t state = {0};
    while (at < n) {
        size_t bytes = ciel_utf8_decode(s + at, n - at, &ch);
        if (ciel_cluster_feed(&state, ch)) {
            if (!cells)
                break;
            cells--;
        }
        at += bytes;
    }
    return at;
}

size_t ciel_utf8_cells(const char *s, size_t n)
{
    size_t count = 0;
    uint32_t ch;
    ciel_cluster_t state = {0};
    for (size_t at = 0; at < n;) {
        at += ciel_utf8_decode(s + at, n - at, &ch);
        count += ciel_cluster_feed(&state, ch);
    }
    return count;
}
