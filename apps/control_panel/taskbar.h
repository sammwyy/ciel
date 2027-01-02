#ifndef CONTROL_PANEL_TASKBAR_H
#define CONTROL_PANEL_TASKBAR_H

#include <ciel/widgets.h>

void taskbar_settings_load(void);
bool taskbar_settings_changed(void);
int  taskbar_settings_apply(void);
void taskbar_settings_paint(ciel_canvas_t *c, int w, int h, int tab,
                            int shell_val, int ux_val);
bool taskbar_settings_click(int x, int y, int w, int h, int tab,
                            int *shell_val, int *ux_val);
bool taskbar_settings_key(ciel_gui_event_t e, int tab,
                          int *shell_val, int *ux_val);

#endif
