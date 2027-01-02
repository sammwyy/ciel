#include <ciel/api.h>
#include <ciel/version.h>
#include <ciel/widgets.h>

static ciel_widget_view_t ui;
static ciel_system_info_t system_info;

static void paint(ciel_widget_view_t *view, ciel_canvas_t *canvas,
                  void *context)
{
    (void)context;
    const ciel_gui_theme_t *theme = &view->theme;
    ciel_canvas_fill(canvas, 0, 0, view->width, view->height,
                      theme->background);
    ciel_canvas_gradient(canvas, 0, 0, view->width, 76, theme->accent_light, theme->background);
    ciel_canvas_icon(canvas, "ciel", 18, 14, 48);
    ciel_canvas_text(canvas, 80, 18, view->width - 96, "Ciel", theme->foreground);
    ciel_canvas_text(canvas, 80, 40, view->width - 96, "Version " CIEL_VERSION, theme->muted);

    const char *labels[] = {"Platform", "User", "Home"};
    const char *values[] = {system_info.platform, ciel_get_user(), ciel_get_home()};
    for (unsigned i = 0; i < sizeof(labels) / sizeof(labels[0]); i++) {
        int y = 84 + (int)i * 23;
        ciel_canvas_text(canvas, 18, y, 82, labels[i], theme->muted);
        ciel_canvas_text(canvas, 102, y, view->width - 116,
                         values[i] && values[i][0] ? values[i] : "-", theme->foreground);
    }
    ciel_canvas_fill(canvas, 18, 162, view->width - 36, 1, theme->border);
    ciel_canvas_text(canvas, 18, 178, view->width - 36, "Crystal SVG icons", theme->foreground);
    ciel_canvas_text(canvas, 18, 198, view->width - 36,
                     "Everaldo.com Design Studio and the KDE Artists", theme->muted);
}

int main(void)
{
    ciel_sysinfo(&system_info);
    if (ciel_widget_open(&ui, "About Ciel", 432, 256) < 0)
        return 1;
    ciel_gui_set_type(ui.handle, CIEL_WIN_DIALOG, -1, -1);
    ui.on_paint = paint;
    if (ciel_widget_flush(&ui) < 0) {
        ciel_widget_close(&ui);
        return 1;
    }

    ciel_gui_event_t event;
    while (ciel_widget_read(&ui, &event) == 1) {
        if (event.type == CIEL_GUI_CLOSE ||
            (event.type == CIEL_GUI_KEY && event.code == CIEL_KEY_ESCAPE))
            break;
        if (event.type == CIEL_GUI_RESIZE)
            ui.dirty = true;
        if (ciel_widget_flush(&ui) < 0)
            break;
    }
    ciel_widget_close(&ui);
    return 0;
}
