#include <ciel/api.h>
#include <ciel/version.h>
#include <ciel/widgets.h>

static ciel_widget_view_t ui;

static void paint(ciel_widget_view_t *view, ciel_canvas_t *canvas,
                  void *context)
{
    (void)context;
    const ciel_gui_theme_t *theme = &view->theme;
    int w = (int)view->width, h = (int)view->height;
    ciel_canvas_fill(canvas, 0, 0, w, h, theme->background);
    ciel_canvas_gradient(canvas, 0, 0, w, 78, theme->accent_light, theme->background);
    ciel_canvas_icon(canvas, "ciel", 20, 15, 48);
    ciel_canvas_text(canvas, 82, 18, w - 98, "Ciel", theme->foreground);
    ciel_canvas_text(canvas, 82, 40, w - 98, "Version " CIEL_VERSION, theme->muted);

    ciel_canvas_text(canvas, 20, 88, w - 40,
                     "A lightweight monolithic and modular operating system.",
                     theme->foreground);

    static const char *const labels[] = { "Version", "Author", "Source" };
    static const char *const values[] = {
        "Ciel " CIEL_VERSION,
        "sammwy",
        "https://github.com/sammwyy/TinOS"
    };
    for (unsigned i = 0; i < 3; i++) {
        int y = 118 + (int)i * 22;
        ciel_canvas_text(canvas, 20, y, 76, labels[i], theme->muted);
        ciel_canvas_text(canvas, 98, y, w - 116, values[i], theme->foreground);
    }

    ciel_canvas_fill(canvas, 20, 192, w - 40, 1, theme->border);
    ciel_canvas_text(canvas, 20, 204, w - 40, "Crystal SVG icons", theme->foreground);
    ciel_canvas_text(canvas, 20, 222, w - 40,
                     "Everaldo.com Design Studio and the KDE Artists", theme->muted);
}

int main(void)
{
    if (ciel_widget_open(&ui, "About Ciel", 440, 258) < 0)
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
        if (event.type == CIEL_GUI_RESIZE || event.type == CIEL_GUI_THEME_CHANGED)
            ui.dirty = true;
        if (ciel_widget_flush(&ui) < 0)
            break;
    }
    ciel_widget_close(&ui);
    return 0;
}
