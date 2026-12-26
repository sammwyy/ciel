#include <ciel/window_manager.h>

void app_icon_draw(int x, int y, int size, const app_entry_t *app)
{
    if (!app->icon_name || !widget_icon_name(x, y, size, app->icon_name))
        widget_icon(x, y, size, ICON_APP);
}
