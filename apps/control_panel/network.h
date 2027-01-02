#ifndef CONTROL_PANEL_NETWORK_H
#define CONTROL_PANEL_NETWORK_H

#include <stdbool.h>
#include <ciel/widgets.h>

enum {
    NET_TAB_STATUS = 0,
    NET_TAB_IP_DNS = 1,
    NET_TAB_CACHE  = 2,
    NET_TAB_PROXY  = 3,
    NET_TAB_CERTS  = 4,
    NET_TAB_COUNT  = 5
};

void network_settings_load(void);
void network_settings_close(void);
void network_settings_tab(int tab);
void network_settings_paint(ciel_canvas_t *c, int w, int h, int page);
bool network_settings_event(ciel_widget_view_t *ui, ciel_gui_event_t e, int page);
void network_settings_timer(ciel_widget_view_t *ui);
const char *network_settings_status(void);

#endif
