#ifndef CIEL_BATTERY_H
#define CIEL_BATTERY_H

#include <ciel/types.h>
#include <uapi/ciel/battery.h>

void battery_attach(void (*read)(ciel_battery_t *), void (*poweroff)(void));
const ciel_battery_t *battery_status(void);
uint64_t battery_shutdown_at(void);
void battery_poll(uint64_t now);
void battery_poweroff(void);

#endif
