#ifndef CIEL_R3_BATTERY_H
#define CIEL_R3_BATTERY_H

#include <ciel/types.h>
#include <uapi/ciel/battery.h>

const ciel_battery_t *battery_status(void);
bool battery_present(void);
uint64_t battery_shutdown_at(void);
bool aml_power_plan_get(unsigned *plan);
bool aml_power_plan_set(unsigned plan);
bool aml_panel_get(ciel_panel_t *out);
bool aml_panel_set(unsigned level);

#endif
