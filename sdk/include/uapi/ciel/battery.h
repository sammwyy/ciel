#ifndef CIEL_UAPI_BATTERY_H
#define CIEL_UAPI_BATTERY_H

#include <stdint.h>

enum { CIEL_BATTERY_NONE, CIEL_BATTERY_ACPI, CIEL_BATTERY_SBS };
enum {
    CIEL_BATTERY_DISCHARGING = 1, CIEL_BATTERY_CHARGING = 2,
    CIEL_BATTERY_CRITICAL = 4, CIEL_BATTERY_LEVEL = 8,
    CIEL_AC_KNOWN = 16, CIEL_AC_ONLINE = 32
};

typedef struct {
    uint32_t source, packs, flags;
    uint32_t percent; /* 0..100 only when CIEL_BATTERY_LEVEL is set */
} ciel_battery_t;

#endif
