#include <ciel/string.h>
#include <ciel/widgets.h>

/* The same controls can be used in custom canvases and in a widget tree. */
static int scaled(int width, unsigned at, unsigned total)
{
    if (!total || width <= 0)
        return 0;
    if (at >= total)
        return width;
    while (total > 0xffffffffu / (unsigned)width) {
        at >>= 1;
        total >>= 1;
    }
    return at * width / total;
}

void ciel_canvas_progress(ciel_canvas_t *c, int x, int y, int w, int h,
                          unsigned value, unsigned maximum)
{
    if (w < 3 || h < 3)
        return;
    ciel_canvas_fill(c, x, y, w, h, c->theme->surface);
    ciel_canvas_gradient(c, x + 1, y + 1, scaled(w - 2, value, maximum), h - 2,
                         c->theme->accent_light, c->theme->accent);
    ciel_canvas_frame(c, x, y, w, h, c->theme->border);
}

void ciel_canvas_checkbox(ciel_canvas_t *c, int x, int y, int w,
                          const char *label, bool checked, bool active)
{
    if (w < 16)
        return;
    const ciel_gui_theme_t *t = c->theme;
    ciel_canvas_fill(c, x, y, 16, 16, t->surface);
    ciel_canvas_frame(c, x, y, 16, 16, active ? t->accent : t->border);
    if (checked)
        for (int i = 0; i <= 9; i++)
            ciel_canvas_fill(c, x + 3 + i, y + (i < 3 ? 7 + i : 13 - i), 2, 2, t->accent);
    ciel_canvas_text(c, x + 22, y, w - 22, label, t->foreground);
}

ciel_box_t ciel_slider_thumb(int x, int y, int w, unsigned at, unsigned total, int knob)
{
    if (knob < 4 || w < knob || !total)
        return (ciel_box_t){0};
    return (ciel_box_t){x + scaled(w - knob, at, total), y - 7, knob, 14};
}

void ciel_canvas_slider(ciel_canvas_t *c, int x, int y, int w, unsigned at,
                        unsigned total, int knob)
{
    if (knob < 4 || w < knob)
        return;
    ciel_canvas_fill(c, x, y - 3, w, 7, c->theme->surface);
    ciel_canvas_frame(c, x, y - 3, w, 7, c->theme->border);
    ciel_canvas_gradient(c, x + 1, y - 2, w - 2, 4, c->theme->border, c->theme->panel);
    ciel_box_t thumb = ciel_slider_thumb(x, y, w, at, total, knob);
    if (!thumb.width)
        return;
    ciel_canvas_button(c, thumb.x, thumb.y, thumb.width, thumb.height, NULL, false);
    for (int i = 4; i < knob - 3; i += 3)
        ciel_canvas_fill(c, thumb.x + i, y - 4, 1, 9, c->theme->muted);
}

int ciel_tab_at(const int *edges, int count, int x)
{
    for (int i = 0; i < count; i++)
        if (x >= edges[i] && x < edges[i + 1])
            return i;
    return -1;
}

void ciel_tabs_layout(ciel_box_t box, int *edges, int count)
{
    if (!edges || count <= 0)
        return;
    for (int i = 0; i <= count; i++)
        edges[i] = box.x + scaled(box.width, i, count);
}

int ciel_tabs_event(ciel_box_t box, const int *edges, int count, int selected,
                    const ciel_gui_event_t *e)
{
    if (!edges || !e || count <= 0)
        return -1;
    if (e->type == CIEL_GUI_KEY && e->code == CIEL_KEY_TAB && (e->mods & CIEL_MOD_CTRL))
        return (selected + count + ((e->mods & CIEL_MOD_SHIFT) ? -1 : 1)) % count;
    if (e->type == CIEL_GUI_MOUSE && (e->code & CIEL_GUI_MOUSE_LEFT) &&
        e->y >= box.y && e->y < box.y + box.height)
        return ciel_tab_at(edges, count, e->x);
    return -1;
}

void ciel_canvas_tabs(ciel_canvas_t *c, const int *edges, int top, int height,
                      const char *const *labels, int count, int selected)
{
    if (c->ty >= top + height + 2 || c->ty + c->height <= top)
        return;
    const ciel_gui_theme_t *t = c->theme;
    for (int i = 0; i < count; i++) {
        bool active = i == selected;
        /* Adjacent tabs share one vertical stroke, not two full frames. */
        int x = edges[i] - (i > 0 && labels[i - 1]);
        int w = edges[i + 1] - x, y = top + (active ? 0 : 2);
        int h = top + height - y;
        if (x + w <= c->tx || x >= c->tx + c->width || !labels[i])
            continue;
        ciel_canvas_gradient(c, x, y, w, h, active ? t->background : t->panel,
                             active ? t->panel : ciel_color_midpoint(t->panel, t->border));
        ciel_canvas_frame(c, x, y, w, h, t->border);
        ciel_canvas_fill(c, x + 1, y + 1, w - 2, 1, t->surface);
        if (active)
            ciel_canvas_fill(c, x + 1, top + height - 2, w - 2, 4, t->panel);
        int pad = (w - (int)font_measure(c->font, labels[i], 256)) / 2;
        ciel_canvas_text(c, x + (pad > 3 ? pad : 3), y + 5, w - 6, labels[i], t->foreground);
    }
}

void ciel_canvas_sidebar_tabs(ciel_canvas_t *c, ciel_box_t b,
                              const char *left, const char *right, bool second)
{
    if (b.width < 24 || b.height < 22 || c->ty >= b.y + b.height + 2 ||
        c->ty + c->height <= b.y)
        return;
    int edges[] = {b.x + 3, b.x + b.width / 2, b.x + b.width - 4};
    const char *labels[] = {left, right};
    int inset = b.height > 26 ? 5 : 2;
    ciel_canvas_fill(c, b.x, b.y, b.width - 1, b.height, c->theme->panel);
    ciel_canvas_fill(c, b.x, b.y + b.height - 1, b.width - 1, 1, c->theme->border);
    ciel_canvas_tabs(c, edges, b.y + inset, b.height - inset, labels, 2, second);
}

static int thumb_size(ciel_scrollbar_t b)
{
    int track = b.height - 2 * b.width;
    if (track <= 12 || b.count <= b.visible)
        return 0;
    int size = scaled(track, b.visible, b.count);
    return size < 12 ? 12 : size;
}

int ciel_scrollbar_position(ciel_scrollbar_t b, int y)
{
    int thumb = thumb_size(b);
    if (!thumb)
        return 0;
    int pos = y - b.y - b.width, track = b.height - 2 * b.width;
    int max = b.count - b.visible;
    if (pos < 0)
        return b.first > 0 ? b.first - 1 : 0;
    if (pos >= track)
        return b.first < max ? b.first + 1 : max;
    return pos < thumb / 2 ? 0 : scaled(max, pos - thumb / 2, track - thumb);
}

void ciel_canvas_scrollbar(ciel_canvas_t *c, ciel_scrollbar_t b)
{
    int x = b.x, w = b.width, bottom = b.y + b.height;
    if (x >= c->tx + c->width || x + w <= c->tx || w < 10 || b.height < 2 * w)
        return;
    ciel_canvas_fill(c, x, b.y, w, b.height, c->theme->background);
    ciel_canvas_frame(c, x, b.y, w, b.height, c->theme->border);
    for (int d = 0; d < 2; d++) {
        int y = d ? bottom - w : b.y;
        ciel_canvas_button(c, x, y, w, w, NULL, false);
        for (int i = 0; i < 5; i++)
            ciel_canvas_fill(c, x + w / 2 - i, y + w / 2 + (d ? 2 - i : i - 2),
                             2 * i + 1, 1, c->theme->foreground);
    }
    int thumb = thumb_size(b);
    if (thumb) {
        int offset = scaled(b.height - 2 * w - thumb, b.first, b.count - b.visible);
        ciel_canvas_button(c, x, b.y + w + offset, w, thumb, NULL, false);
    }
}
