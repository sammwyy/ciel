#include <deflate.h>
#include "bridge.h"

/* zlib1.dll uses cdecl. A NULL buffer asks for the initial value. */
static unsigned crc32(unsigned previous, const void *data, unsigned bytes)
{
    return data ? deflate_crc32(previous, data, bytes) : 0;
}

void *ciel_win_resolve(const char *symbol, uint16_t ordinal)
{
    (void)ordinal;
    if (symbol) { EXPORT(crc32); }
    return NULL;
}
