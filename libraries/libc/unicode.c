#include <stdint.h>
#include <wctype.h>

typedef struct {
    uint32_t first;
    uint16_t span, step;
    int32_t delta;
} mapping_t;

#include "unicode_tables.h"

#define COUNT(a) (sizeof(a) / sizeof(*(a)))

static unsigned flags(wint_t c)
{
    if (c > 0x10ffff)
        return 0;
    unsigned low = 0, high = COUNT(properties);
    while (low + 1 < high) {
        unsigned mid = (low + high) / 2;
        if (c < properties[mid] >> 10)
            high = mid;
        else
            low = mid;
    }
    return properties[low] & 1023;
}

static wint_t convert(wint_t c, const mapping_t *table, unsigned count)
{
    unsigned low = 0;
    while (low < count) {
        unsigned mid = (low + count) / 2;
        const mapping_t *m = table + mid;
        if (c < m->first)
            count = mid;
        else if (c - m->first > m->span)
            low = mid + 1;
        else
            return m->step == 2 && ((c - m->first) & 1) ? c : c + m->delta;
    }
    return c;
}

wint_t towlower(wint_t c) { return convert(c, lower, COUNT(lower)); }
wint_t towupper(wint_t c) { return convert(c, upper, COUNT(upper)); }
int iswalpha(wint_t c) { return flags(c) & 1; }
int iswalnum(wint_t c) { return flags(c) & 3; }
int iswdigit(wint_t c) { return flags(c) & 2; }
int iswlower(wint_t c) { return flags(c) & 4; }
int iswupper(wint_t c) { return flags(c) & 8; }
int iswcntrl(wint_t c) { return flags(c) & 16; }
int iswprint(wint_t c) { return flags(c) & 64; }
int iswspace(wint_t c) { return flags(c) & 256; }
int iswgraph(wint_t c) { return (flags(c) & (64 | 256)) == 64; }
int iswpunct(wint_t c) { return (flags(c) & (64 | 256 | 3)) == 64; }
int iswblank(wint_t c) { return c == '\t' || (flags(c) & (64 | 256)) == (64 | 256); }
int iswxdigit(wint_t c) { return c - '0' < 10 || (c | 32) - 'a' < 6; }

int ciel_unicode_width(wint_t c)
{
    unsigned f = flags(c);
    if (!c || (f & 32))
        return 0;
    return !(f & 64) ? -1 : (f & 128) ? 2 : 1;
}
