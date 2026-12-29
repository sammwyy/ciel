#ifndef CIEL_ALPS_H
#define CIEL_ALPS_H

#include <ciel/types.h>

enum { ALPS_UNKNOWN, ALPS_GLIDEPOINT, ALPS_DUALPOINT };

/* Standard PS/2 resolution, scaling and status requests only. A plain
 * mouse can match E6, but not the corresponding model signature. */
static inline unsigned alps_identify(bool (*command)(uint8_t), int (*read_byte)(void))
{
    for (unsigned scale = 0xe6; scale <= 0xe7; scale++) {
        if (!command(0xe8) || !command(0) || !command(scale) || !command(scale) ||
            !command(scale) || !command(0xe9))
            return ALPS_UNKNOWN;
        int a = read_byte(), b = read_byte(), c = read_byte();
        if (scale == 0xe6) {
            if ((a & ~7) || b || (c != 10 && c != 100))
                return ALPS_UNKNOWN;
        } else if (b == 2) {
            if (a == 0x22 && c == 0x14)
                return ALPS_DUALPOINT;
            if (a == 0x53 && (c == 10 || c == 20))
                return ALPS_GLIDEPOINT;
        }
    }
    return ALPS_UNKNOWN;
}

#endif
