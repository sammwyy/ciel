#include <ciel/widgets.h>

static bool inside(ciel_box_t b, int x, int y)
{
    return x >= b.x && x < b.x + b.width && y >= b.y && y < b.y + b.height;
}

void ciel_canvas_combo(ciel_canvas_t *c, ciel_box_t b, const char *text,
                       bool enabled, bool focused, bool expanded)
{
    const ciel_gui_theme_t *t = c->theme;
    int x = b.x, y = b.y, w = b.width, h = b.height;
    if (w < 24 || h < 18)
        return;
    ciel_canvas_fill(c, x, y, w, h, enabled ? t->surface : t->background);
    ciel_canvas_frame(c, x, y, w, h, enabled && focused ? t->accent : t->border);
    ciel_canvas_text(c, x + 7, y + (h - 16) / 2, w - (enabled ? 36 : 12), text,
                     enabled ? t->foreground : t->muted);
    if (enabled) {
        ciel_canvas_button(c, x + w - 24, y + 1, 23, h - 2, "", expanded);
        for (int i = 0; i < 5; i++)
            ciel_canvas_fill(c, x + w - 17 + i, y + h / 2 - 2 + i, 9 - i * 2, 1, t->foreground);
    }
}

enum { ROW = 22 };

static ciel_box_t popup(ciel_combo_layout_t l)
{
    int n = l.rows < l.count ? l.rows : l.count;
    int h = n * ROW + 2;
    int y = l.field.y >= h ? l.field.y - h : l.field.y + l.field.height;
    return (ciel_box_t){l.field.x, y, l.field.width, h};
}

void ciel_canvas_choices(ciel_canvas_t *c, ciel_combo_layout_t l, ciel_combo_t s,
                         ciel_choice_text_t text, void *context)
{
    if (!s.expanded || !text || l.rows < 1 || l.count < 1)
        return;
    ciel_box_t b = popup(l);
    if (c->tx >= b.x + b.width || c->tx + c->width <= b.x ||
        c->ty >= b.y + b.height || c->ty + c->height <= b.y)
        return;
    ciel_canvas_fill(c, b.x, b.y, b.width, b.height, c->theme->surface);
    ciel_canvas_frame(c, b.x, b.y, b.width, b.height, c->theme->border);
    int w = b.width - (l.count > l.rows ? 24 : 2);
    ciel_rows_t rows = {b.y + 1, ROW, s.first, l.rows, l.count};
    ciel_range_t range = ciel_canvas_rows(c, rows);
    for (int i = range.begin; i < range.end; i++) {
        char label[64] = "";
        text(i, label, sizeof(label), context);
        int y = rows.top + (i - s.first) * ROW;
        if (i == s.highlight)
            ciel_canvas_fill(c, b.x + 1, y, w, ROW, c->theme->selection);
        ciel_canvas_text(c, b.x + 7, y + 3, w - 10, label,
                         i == s.highlight ? c->theme->accent_text : c->theme->foreground);
    }
    if (l.rows < l.count && l.rows >= 2) {
        ciel_canvas_button(c, b.x + b.width - 23, b.y + 1, 22, ROW, "^", false);
        ciel_canvas_button(c, b.x + b.width - 23, b.y + b.height - ROW - 1, 22, ROW, "v", false);
    }
}

static void reveal(ciel_combo_t *s, ciel_combo_layout_t l)
{
    if (s->highlight >= l.count) s->highlight = l.count - 1;
    if (s->highlight < 0) s->highlight = 0;
    if (s->highlight < s->first) s->first = s->highlight;
    if (s->highlight - s->first >= l.rows) s->first = s->highlight - l.rows + 1;
}

void ciel_combo_open(ciel_combo_t *s, ciel_combo_layout_t l, int selected)
{
    *s = (ciel_combo_t){0, selected, l.rows > 0 && l.count > 1};
    if (s->expanded)
        reveal(s, l);
}

bool ciel_combo_event(ciel_combo_t *s, ciel_combo_layout_t l, const ciel_gui_event_t *e)
{
    if (!s->expanded || l.count < 1 || l.rows < 1)
        return false;
    if (e->type == CIEL_GUI_KEY) {
        if (e->code == CIEL_KEY_ENTER || e->ch == ' ') {
            s->expanded = false;
            return true;
        }
        switch (e->code) {
        case CIEL_KEY_UP: s->highlight--; break;
        case CIEL_KEY_DOWN: s->highlight++; break;
        case CIEL_KEY_HOME: s->highlight = 0; break;
        case CIEL_KEY_END: s->highlight = l.count - 1; break;
        case CIEL_KEY_ESCAPE: s->expanded = false; break;
        }
    } else if (e->type == CIEL_GUI_MOUSE && e->ch)
        s->highlight += (int32_t)e->ch > 0 ? -1 : 1;
    else if (e->type == CIEL_GUI_MOUSE && (e->code & CIEL_GUI_MOUSE_LEFT)) {
        ciel_box_t b = popup(l);
        int row = ciel_row_at((ciel_rows_t){b.y + 1, ROW, s->first, l.rows, l.count}, e->y);
        if (!inside(b, e->x, e->y) || row < 0)
            s->expanded = false;
        else if (l.rows < l.count && l.rows >= 2 && e->x >= b.x + b.width - 23) {
            if (row == s->first) s->highlight = row - 1;
            if (row == s->first + l.rows - 1) s->highlight = row + 1;
        } else {
            s->highlight = row;
            s->expanded = false;
            return true;
        }
    } else if (e->type == CIEL_GUI_BLUR || e->type == CIEL_GUI_RESIZE)
        s->expanded = false;
    reveal(s, l);
    return false;
}

static ciel_box_t radio(ciel_radios_t g, int i)
{
    int step = (g.box.width + g.gap) / g.count;
    return (ciel_box_t){g.box.x + i * step, g.box.y, step - g.gap, g.box.height};
}

int ciel_radio_at(ciel_radios_t g, int x, int y)
{
    for (int i = 0; i < g.count; i++)
        if (inside(radio(g, i), x, y))
            return i;
    return -1;
}

void ciel_canvas_radios(ciel_canvas_t *c, ciel_radios_t g, const char *const *labels,
                        int selected)
{
    static const int radius[] = {2, 4, 5, 6, 6, 7, 7, 7, 7, 7, 6, 6, 5, 4, 2};
    for (int i = 0; i < g.count; i++) {
        ciel_box_t b = radio(g, i);
        int y = b.y + (b.height - 16) / 2;
        if (c->ty >= y + 16 || c->ty + c->height <= y ||
            c->tx >= b.x + b.width || c->tx + c->width <= b.x)
            continue;
        for (int k = 0; k < 15; k++) {
            int r = radius[k], x = b.x + 8;
            ciel_canvas_fill(c, x - r, y + k, 2*r + 1, 1, c->theme->border);
            if (k && k != 14)
                ciel_canvas_fill(c, x - r + 1, y + k, 2*r - 1, 1, c->theme->surface);
            if (i == selected && k >= 4 && k <= 10) {
                int dot = k == 4 || k == 10 ? 1 : 3;
                ciel_canvas_fill(c, x - dot, y + k, 2*dot + 1, 1, c->theme->accent);
            }
        }
        ciel_canvas_text(c, b.x + 22, y, b.width - 22, labels[i], c->theme->foreground);
    }
}

static ciel_box_t dialog_button(ciel_box_t b, bool accept)
{
    if (b.width < 256) {
        int width = (b.width - 24) / 2;
        return (ciel_box_t){b.x + 8 + (accept ? 0 : width + 8),
                            b.y + b.height - 38, width, 27};
    }
    return (ciel_box_t){b.x + b.width - (accept ? 242 : 120),
                        b.y + b.height - 38, accept ? 114 : 106, 27};
}

void ciel_canvas_dialog(ciel_canvas_t *c, ciel_dialog_t d)
{
    ciel_box_t b = d.box;
    int x = b.x, y = b.y, w = b.width, h = b.height;
    const ciel_gui_theme_t *t = c->theme;
    ciel_canvas_fill(c, x + 3, y + 3, w, h, t->border);
    ciel_canvas_fill(c, x, y, w, h, t->panel);
    if (d.title) {
        ciel_canvas_frame(c, x, y, w, h, t->accent);
        ciel_canvas_gradient(c, x + 1, y + 1, w - 2, 23, t->accent_light, t->accent);
        ciel_canvas_text(c, x + 12, y + 5, w - 28, d.title, t->accent_text);
    }
    for (int i = 0; i < 2; i++) {
        const char *label = i ? d.accept : d.cancel;
        ciel_box_t button = dialog_button(b, i);
        if (label)
            ciel_canvas_button(c, button.x, button.y, button.width, button.height, label, !i);
    }
}

int ciel_dialog_event(ciel_dialog_t d, const ciel_gui_event_t *event)
{
    /* Never accept a destructive action on an incidental Enter. */
    if (event->type == CIEL_GUI_KEY &&
        (event->code == CIEL_KEY_ESCAPE || event->code == CIEL_KEY_ENTER))
        return CIEL_DIALOG_CANCEL;
    if (event->type == CIEL_GUI_MOUSE && (event->code & CIEL_GUI_MOUSE_LEFT)) {
        if (d.accept && inside(dialog_button(d.box, true), event->x, event->y))
            return CIEL_DIALOG_ACCEPT;
        if (d.cancel && inside(dialog_button(d.box, false), event->x, event->y))
            return CIEL_DIALOG_CANCEL;
    }
    return CIEL_DIALOG_WAIT;
}
