#ifndef CONTROL_PANEL_BACKGROUND_H
#define CONTROL_PANEL_BACKGROUND_H

#include <ciel/widgets.h>

void background_load(void);
void background_paint(ciel_canvas_t *c, int w, int h, unsigned mode, int ux_flags);
bool background_event(ciel_gui_event_t e, int w, int h, int *mode, int *ux_flags);
bool background_changed(int mode);
int background_apply(int mode);
void background_collapse(void);
void background_close(void);

#endif
