#ifndef CIEL_POWER_EC_H
#define CIEL_POWER_EC_H

#include <ciel/device/battery.h>
#include <uacpi/uacpi.h>

void ec_probe(void);
bool sbs_probe(void);
void sbs_read(ciel_battery_t *b);

#endif
