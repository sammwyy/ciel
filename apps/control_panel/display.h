#ifndef CONTROL_PANEL_DISPLAY_H
#define CONTROL_PANEL_DISPLAY_H

#include <ciel/widgets.h>

void display_load(void);
bool display_refresh(void);
bool display_changed(void);
bool display_apply(void);
void display_collapse(void);
void display_paint(ciel_canvas_t *canvas, int x, int width, int height);
enum display_action { DISPLAY_PASS, DISPLAY_HANDLED, DISPLAY_APPLY };
enum display_action display_event(const ciel_gui_event_t *event, int x, int width, int height);

#endif
