#ifndef CIEL_UI_MENU_H
#define CIEL_UI_MENU_H

#include <ciel/widgets.h>

bool menu_event(ciel_widget_view_t *view, const ciel_gui_event_t *event);
bool popup_event(ciel_widget_view_t *view, const ciel_gui_event_t *event, unsigned *action);
void paint_popup(ciel_canvas_t *canvas, const ciel_popup_t *menu);

#endif
