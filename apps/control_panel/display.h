#ifndef CONTROL_PANEL_DISPLAY_H
#define CONTROL_PANEL_DISPLAY_H

#include <ciel/widgets.h>

void display_load(void);
void display_paint(ciel_canvas_t *canvas, int x, int width, int height);
bool display_event(const ciel_gui_event_t *event, int x, int width, int height);

#endif
