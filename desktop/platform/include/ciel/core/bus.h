#ifndef CIEL_R3_BUS_H
#define CIEL_R3_BUS_H

#include <ciel/types.h>

enum {
    BUS_WALLPAPER_CHANGED = 1,
};

typedef struct {
    unsigned type;
    uint32_t a, b, c;
} bus_event_t;

static inline void bus_publish(const bus_event_t *ev) { (void)ev; }

#endif
