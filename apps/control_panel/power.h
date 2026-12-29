#ifndef CONTROL_PANEL_POWER_H
#define CONTROL_PANEL_POWER_H

#include <ciel/widgets.h>

void power_refresh(void);
bool power_changed(void);
bool power_apply(void);
void power_paint(ciel_canvas_t *c, int x, int width);
void power_event(ciel_gui_event_t event, int width);

#endif
