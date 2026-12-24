#include <ciel/string.h>
#include <ciel/widgets.h>

static ciel_widget_view_t ui;
static ciel_system_info_t info;

static void row(ciel_canvas_t *canvas, int y, const char *label,
                const char *value, int width, const ciel_gui_theme_t *theme)
{
    ciel_canvas_text(canvas, 18, y, 126, label, theme->muted);
    ciel_canvas_text(canvas, 148, y, width - 164, value, theme->foreground);
}

static void numeric_row(ciel_canvas_t *canvas, int y, const char *label,
                        uint32_t value, const char *unit, int width,
                        const ciel_gui_theme_t *theme)
{
    char text[32];
    ciel_u32(text, value);
    ciel_strlcpy(text + strlen(text), unit, sizeof(text) - strlen(text));
    row(canvas, y, label, text, width, theme);
}

static void paint(ciel_widget_view_t *view, ciel_canvas_t *canvas,
                  void *context)
{
    (void)context;
    const ciel_gui_theme_t *theme = &view->theme;
    int w = (int)view->width, h = (int)view->height;
    ciel_canvas_fill(canvas, 0, 0, w, h, theme->background);
    ciel_canvas_icon(canvas, "chip", 16, 14, 32);
    ciel_canvas_text(canvas, 60, 22, w - 70,
                      "System Information", theme->foreground);
    ciel_canvas_fill(canvas, 12, 56, w - 24, 1, theme->border);
    int y = 70;
    row(canvas, y, "system", "Ciel 1.0.0", w, theme); y += 22;
    row(canvas, y, "CPU", info.cpu, w, theme); y += 22;
    row(canvas, y, "platform", info.platform, w, theme); y += 22;
    row(canvas, y, "clock", info.clock, w, theme); y += 22;
    numeric_row(canvas, y, "uptime", info.uptime_ms / 1000, " s", w, theme);
    y += 28;
    ciel_canvas_fill(canvas, 12, y, w - 24, 1, theme->border);
    y += 12;
    numeric_row(canvas, y, "RAM total", info.memory_total_kib,
                " KiB", w, theme); y += 22;
    numeric_row(canvas, y, "RAM free", info.memory_free_kib,
                " KiB", w, theme); y += 22;
    char resolution[32];
    ciel_u32(resolution, info.screen_width);
    ciel_strlcpy(resolution + strlen(resolution), " x ",
                  sizeof(resolution) - strlen(resolution));
    char number[11];
    ciel_u32(number, info.screen_height);
    ciel_strlcpy(resolution + strlen(resolution), number,
                  sizeof(resolution) - strlen(resolution));
    row(canvas, y, "display", resolution, w, theme); y += 22;
    numeric_row(canvas, y, "filesystem", info.fs_nodes, " nodes", w, theme);

    int bar_y = h - 35;
    int bar_w = w - 36;
    ciel_canvas_fill(canvas, 18, bar_y, bar_w, 14, 0x181d28u);
    uint32_t used = info.memory_total_kib > info.memory_free_kib ?
                    info.memory_total_kib - info.memory_free_kib : 0;
    int filled = info.memory_total_kib ?
        (int)(used * (uint32_t)bar_w / info.memory_total_kib) : 0;
    ciel_canvas_fill(canvas, 18, bar_y, filled, 14, theme->accent_light);
    ciel_canvas_frame(canvas, 18, bar_y, bar_w, 14, theme->border);
}

static void show_info(void)
{
    if (ciel_sysinfo(&info) == 0) {
        ui.dirty = true;
        ciel_widget_flush(&ui);
    }
}

int main(void)
{
    ciel_system_info_t system;
    bool roomy = ciel_sysinfo(&system) == 0 &&
                 system.memory_total_kib >= 12288;
    if (ciel_widget_open(&ui, "System Information",
                          roomy ? 540 : 480, roomy ? 420 : 355) < 0)
        return 1;
    ui.on_paint = paint;
    ciel_gui_timer(ui.handle, 1000);
    show_info();
    ciel_gui_event_t event;
    while (ciel_gui_event(ui.handle, &event) == 1) {
        if (event.type == CIEL_GUI_CLOSE ||
            (event.type == CIEL_GUI_KEY &&
             event.code == CIEL_KEY_ESCAPE))
            break;
        if (event.type == CIEL_GUI_TIMER ||
            event.type == CIEL_GUI_RESIZE ||
            (event.type == CIEL_GUI_KEY &&
             (event.ch == 'r' || event.ch == 'R')))
            show_info();
    }
    ciel_widget_close(&ui);
    return 0;
}
