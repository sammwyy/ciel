#include <ciel/unicode.h>

typedef struct { uint32_t cp, first, second; } decomposition_t;
#include "unicode_sequences.h"

#define COUNT(a) (sizeof(a) / sizeof(*(a)))
enum { S_BASE = 0xac00, L_BASE = 0x1100, V_BASE = 0x1161, T_BASE = 0x11a7,
       L_COUNT = 19, V_COUNT = 21, T_COUNT = 28, N_COUNT = V_COUNT * T_COUNT,
       S_COUNT = L_COUNT * N_COUNT };

static unsigned property(const uint32_t *table, unsigned count, uint32_t cp)
{
    unsigned lo = 0;
    while (lo + 1 < count) {
        unsigned mid = (lo + count) / 2;
        if ((table[mid] >> 8) > cp)
            count = mid;
        else
            lo = mid;
    }
    return table[lo] & 255;
}

static unsigned combining(uint32_t cp)
{
    return cp < 0x300 ? 0 : property(classes, COUNT(classes), cp);
}

static uint32_t compose(uint32_t a, uint32_t b)
{
    if (a - L_BASE < L_COUNT && b - V_BASE < V_COUNT)
        return S_BASE + ((a - L_BASE) * V_COUNT + b - V_BASE) * T_COUNT;
    if (a - S_BASE < S_COUNT && (a - S_BASE) % T_COUNT == 0 &&
        b > T_BASE && b - T_BASE < T_COUNT)
        return a + b - T_BASE;
    if (b < 0x300)
        return 0;
    unsigned lo = 0, hi = COUNT(compositions);
    while (lo < hi) {
        unsigned mid = (lo + hi) / 2;
        const decomposition_t *d = decompositions + compositions[mid];
        if (a == d->first && b == d->second)
            return d->cp;
        if (a < d->first || (a == d->first && b < d->second))
            hi = mid;
        else
            lo = mid + 1;
    }
    return 0;
}

static size_t decompose(uint32_t cp, uint32_t *out, size_t n, size_t cap)
{
    if (n >= cap || cp > 0x10ffff || cp - 0xd800 < 0x800)
        return SIZE_MAX;
    if (cp - S_BASE < S_COUNT) {
        unsigned s = cp - S_BASE, t = s % T_COUNT;
        unsigned count = t ? 3 : 2;
        if (cap - n < count)
            return SIZE_MAX;
        if (out) {
            out[n] = L_BASE + s / N_COUNT;
            out[n+1] = V_BASE + (s % N_COUNT) / T_COUNT;
            if (t)
                out[n+2] = T_BASE + t;
        }
        return n + count;
    }
    unsigned lo = 0, hi = cp < 0xc0 ? 0 : COUNT(decompositions);
    while (lo < hi) {
        unsigned mid = (lo + hi) / 2;
        const decomposition_t *d = decompositions + mid;
        if (cp == d->cp) {
            n = decompose(d->first, out, n, cap);
            return d->second ? decompose(d->second, out, n, cap) : n;
        }
        if (cp < d->cp)
            hi = mid;
        else
            lo = mid + 1;
    }
    if (out) {
        unsigned cls = combining(cp);
        size_t i = n;
        while (cls && i && combining(out[i-1]) > cls) {
            out[i] = out[i-1];
            i--;
        }
        out[i] = cp;
    }
    return n + 1;
}

size_t ciel_normalize(const uint32_t *src, size_t length, uint32_t *out, size_t capacity, int form)
{
    if ((form != CIEL_NFD && form != CIEL_NFC) || (!src && length))
        return SIZE_MAX;
    size_t n = 0;
    for (size_t i = 0; i < length; i++) {
        n = decompose(src[i], out, n, out ? capacity : SIZE_MAX / sizeof(*out));
        if (n == SIZE_MAX)
            return n;
    }
    if (!out || form == CIEL_NFD)
        return n;
    size_t starter = SIZE_MAX, used = 0;
    unsigned last = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned cls = combining(out[i]);
        if (starter != SIZE_MAX && (!last || last < cls)) {
            uint32_t merged = compose(out[starter], out[i]);
            if (merged) {
                out[starter] = merged;
                continue;
            }
        }
        if (!cls)
            starter = used;
        last = cls;
        out[used++] = out[i];
    }
    return used;
}

size_t ciel_grapheme(const uint32_t *src, size_t length)
{
    enum { PICTURE = 16, CONSONANT = 32, EXTEND = 64, LINKER = 128 };
    unsigned prev = G_Other, indic = 0, emoji = 0, regional = 0;
    for (size_t i = 0; i < length; i++) {
        uint32_t cp = src[i];
        if (cp > 0x10ffff || cp - 0xd800 < 0x800)
            return i ? i : 1;
        unsigned prop = property(clusters, COUNT(clusters), cp);
        unsigned g = prop & 15;
        if (cp - S_BASE < S_COUNT)
            g = (cp - S_BASE) % T_COUNT ? G_LVT : G_LV;
        if (i) {
            if (prev == G_CR && g == G_LF)
                return i + 1;
            if ((g >= G_CR && g <= G_Control) || (prev >= G_CR && prev <= G_Control))
                return i;
            if (!((prev == G_L && (g == G_L || g == G_V || g == G_LV || g == G_LVT)) ||
                  ((prev == G_LV || prev == G_V) && (g == G_V || g == G_T)) ||
                  ((prev == G_LVT || prev == G_T) && g == G_T) ||
                  g == G_Extend || g == G_ZWJ || g == G_SpacingMark || prev == G_Prepend ||
                  (indic == 2 && (prop & CONSONANT)) || (emoji == 2 && (prop & PICTURE)) ||
                  (regional && g == G_Regional_Indicator)))
                return i;
        }
        /* Track consonant/linker and pictograph/ZWJ contexts without rescans. */
        if (prop & CONSONANT)
            indic = 1;
        else if (indic && (prop & LINKER))
            indic = 2;
        else if (!(prop & EXTEND))
            indic = 0;
        if (prop & PICTURE)
            emoji = 1;
        else if (emoji == 1 && g == G_ZWJ)
            emoji = 2;
        else if (emoji != 1 || g != G_Extend)
            emoji = 0;
        regional = g == G_Regional_Indicator && !regional;
        prev = g;
    }
    return length;
}
