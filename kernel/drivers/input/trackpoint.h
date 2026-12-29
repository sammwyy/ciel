#ifndef CIEL_TRACKPOINT_H
#define CIEL_TRACKPOINT_H

#include <ciel/device/input.h>

/* IBM TrackPoint System 4.0, 2.4.18. Never enter transparent mode or
 * reprogram the external port; the controller merges relative reports. */
static inline bool trackpoint_identify(bool (*command)(uint8_t), int (*read_byte)(void))
{
    if (!command(0xe1))
        return false;
    int id = read_byte();
    int revision = read_byte();
    return id == 1 && revision >= 1 && revision <= 12;
}

static inline int trackpoint_scroll(int *remainder, int *dx, int *dy, uint8_t buttons)
{
    if (!(buttons & MOUSE_MIDDLE)) {
        *remainder = 0;
        return 0;
    }
    *remainder -= *dy;
    *dx = *dy = 0;
    int wheel = *remainder / 12;
    *remainder %= 12;
    return wheel;
}

#endif
