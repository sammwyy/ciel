#include "display.h"
#include <ciel/string.h>

enum { SIZE, DEPTH, RATE, APPLY, ROW = 22, FIELD = 25, LABEL = 110 };
static const char *const labels[] = { "Resolution", "Colors", "Refresh rate" };
static ciel_display_modes_t list;
static ciel_display_mode_t pending;
static int focus, highlight, first;
static bool expanded;
static const char *notice;

static bool same(ciel_display_mode_t a, ciel_display_mode_t b, int fields)
{
    return (!fields || (a.width == b.width && a.height == b.height)) &&
           (fields < 2 || a.bpp == b.bpp) && (fields < 3 || a.hz == b.hz);
}

void display_load(void)
{
    if (ciel_ioctl(0, CIEL_IOCTL_DISPLAY_LIST, (unsigned)(uintptr_t)&list) < 0)
        list.count = 0;
    /* Adjacent entries share their resolution, then depth, then rate. */
    for (unsigned i = 1; i < list.count; i++) {
        ciel_display_mode_t m = list.modes[i];
        unsigned j = i;
        while (j) {
            ciel_display_mode_t n = list.modes[j - 1];
            if (n.width != m.width ? n.width > m.width :
                n.height != m.height ? n.height > m.height :
                n.bpp != m.bpp ? n.bpp > m.bpp : n.hz >= m.hz)
                break;
            list.modes[j] = n;
            j--;
        }
        list.modes[j] = m;
    }
    pending = list.current;
    focus = SIZE;
    expanded = false;
    notice = NULL;
}

/* Only list values compatible with the fields selected above this one. */
static int options(int field, int row, ciel_display_mode_t *out)
{
    int count = 0;
    for (unsigned i = 0; i < list.count; i++) {
        ciel_display_mode_t m = list.modes[i];
        if (!same(m, pending, field) ||
            (i && same(m, list.modes[i - 1], field + 1)))
            continue;
        if (out && count == row)
            *out = m;
        count++;
    }
    return count;
}

static void select_row(void)
{
    ciel_display_mode_t choice = pending;
    options(focus, highlight, &choice);
    /* Keep the previous depth if the new resolution offers it. */
    if (focus == SIZE)
        for (unsigned i = 0; i < list.count; i++)
            if (same(list.modes[i], choice, 1) && list.modes[i].bpp == pending.bpp) {
                choice = list.modes[i];
                break;
            }
    pending = choice;
    expanded = false;
    notice = NULL;
}

static void format(char text[32], ciel_display_mode_t m, int field)
{
    if (field == SIZE) {
        ciel_u32(text, m.width);
        ciel_strlcpy(text + strlen(text), " x ", 4);
        ciel_u32(text + strlen(text), m.height);
    } else if (field == DEPTH) {
        ciel_strlcpy(text, m.bpp == 16 ? "High Color (16 bit)" : "True Color (32 bit)", 32);
    } else if (!m.hz) {
        ciel_strlcpy(text, "Automatic", 32);
    } else {
        ciel_u32(text, m.hz);
        ciel_strlcpy(text + strlen(text), " Hz", 4);
    }
}

static int top(int height) { return height - 190; }
static int gap(int height) { return height < 350 ? 30 : 33; }
static int field_y(int height, int field) { return top(height) + gap(height) * field; }
static int rows(int height)
{
    int room = (field_y(height, focus) - 39) / ROW;
    return room < 1 ? 1 : room > 8 ? 8 : room;
}

void display_paint(ciel_canvas_t *c, int x, int width, int height)
{
    const ciel_gui_theme_t *t = c->theme;
    if (!list.count) {
        ciel_canvas_text(c, x, 84, width, "No display information", t->muted);
        return;
    }
    char text[32];
    int y;
    int left = x + LABEL, w = width - LABEL;
    for (int f = SIZE; f <= RATE; f++) {
        y = field_y(height, f);
        bool enabled = options(f, 0, NULL) > 1;
        format(text, pending, f);
        ciel_canvas_text(c, x, y + 6, LABEL, labels[f], t->foreground);
        ciel_canvas_fill(c, left, y, w, FIELD, enabled ? 0xffffff : t->panel_light);
        ciel_canvas_frame(c, left, y, w, FIELD, enabled && focus == f ? t->accent : t->border);
        ciel_canvas_text(c, left + 7, y + 6, w - (enabled ? 36 : 12), text,
                         enabled ? t->foreground : t->muted);
        if (enabled) {
            ciel_canvas_button(c, left + w - 24, y + 1, 23, FIELD - 2, "", expanded && focus == f);
            for (int i = 0; i < 5; i++)
                ciel_canvas_fill(c, left + w - 17 + i, y + 10 + i, 9 - i * 2, 1, t->foreground);
        }
    }
    y = height - 83;
    format(text, list.current, SIZE);
    ciel_strlcpy(text + strlen(text), list.current.bpp == 16 ? " / 16-bit" : " / 32-bit", 12);
    ciel_canvas_text(c, x, y + 4, LABEL, "Current", t->muted);
    ciel_canvas_text(c, x + 74, y + 4, width - 140, text, t->muted);
    if (display_changed())
        ciel_canvas_button(c, x + width - 61, y, 61, 24, "Reset", false);
    if (notice)
        ciel_canvas_text(c, x, y + 24, width, notice, t->muted);
    if (focus == APPLY)
        ciel_canvas_frame(c, c->surface_width - 88, height - 34, 76, 28, t->accent);
    if (!expanded)
        return;
    int n = options(focus, 0, NULL), visible = rows(height);
    if (visible > n)
        visible = n;
    int h = visible * ROW;
    y = field_y(height, focus) - h - 2;
    ciel_canvas_fill(c, left, y, w, h + 2, t->surface);
    ciel_canvas_frame(c, left, y, w, h + 2, t->border);
    for (int r = 0; r < visible; r++) {
        bool active = first + r == highlight;
        ciel_display_mode_t m = pending;
        options(focus, first + r, &m);
        format(text, m, focus);
        int ry = y + 1 + r * ROW;
        int rw = w - (visible < n ? 24 : 2);
        if (active)
            ciel_canvas_fill(c, left + 1, ry, rw, ROW, t->selection);
        ciel_canvas_text(c, left + 7, ry + 3, rw - 10, text,
                         active ? 0xffffff : t->foreground);
    }
    if (visible < n) {
        ciel_canvas_button(c, left + w - 23, y + 1, 22, ROW, "^", false);
        ciel_canvas_button(c, left + w - 23, y + h - ROW + 1, 22, ROW, "v", false);
    }
}

void display_collapse(void) { expanded = false; }

bool display_changed(void) { return !same(pending, list.current, 3); }

bool display_apply(void)
{
    if (!display_changed())
        return true;
    int result = ciel_ioctl(0, CIEL_IOCTL_DISPLAY_APPLY, (unsigned)(uintptr_t)&pending);
    display_load();
    notice = result ? "Could not switch. Modes refreshed." : "Display settings applied";
    return !result;
}

static void activate(void)
{
    int n = options(focus, 0, NULL);
    if (n < 2)
        return;
    first = highlight = 0;
    for (int r = 0; r < n; r++) {
        ciel_display_mode_t m = pending;
        options(focus, r, &m);
        if (same(m, pending, focus + 1))
            highlight = r;
    }
    expanded = true;
}

enum display_action display_event(const ciel_gui_event_t *e, int x, int width, int height)
{
    int left = x + LABEL, right = x + width;
    if (e->type == CIEL_GUI_RESIZE) {
        expanded = false;
        return DISPLAY_PASS;
    }
    if (e->type == CIEL_GUI_KEY) {
        if (e->code == CIEL_KEY_ESCAPE && expanded)
            expanded = false;
        else if (e->code == CIEL_KEY_TAB) {
            expanded = false;
            do {
                focus = (focus + ((e->mods & CIEL_MOD_SHIFT) ? 3 : 1)) % 4;
            } while (focus != APPLY && options(focus, 0, NULL) < 2);
        } else if (e->code == CIEL_KEY_ENTER || e->ch == ' ') {
            if (focus == APPLY)
                return DISPLAY_APPLY;
            if (expanded)
                select_row();
            else
                activate();
        } else if (e->code == CIEL_KEY_DOWN || e->code == CIEL_KEY_UP) {
            if (!expanded && focus != APPLY)
                activate();
            else if (expanded)
                highlight += e->code == CIEL_KEY_DOWN ? 1 : -1;
        } else if (expanded && (e->code == CIEL_KEY_HOME || e->code == CIEL_KEY_END))
            highlight = e->code == CIEL_KEY_HOME ? 0 : options(focus, 0, NULL) - 1;
        else
            return DISPLAY_PASS;
    } else if (e->type == CIEL_GUI_MOUSE && expanded && e->ch) {
        highlight += (int32_t)e->ch > 0 ? -1 : 1;
    } else if (e->type == CIEL_GUI_MOUSE && e->code == CIEL_GUI_MOUSE_LEFT) {
        if (expanded) {
            int n = options(focus, 0, NULL), visible = rows(height);
            if (visible > n)
                visible = n;
            int dy = e->y - field_y(height, focus) + visible * ROW + 1;
            if (e->x < left || e->x >= right || dy < 0 || dy / ROW >= visible ||
                first + dy / ROW >= n)
                expanded = false;
            else if (visible < n && e->x >= right - 23) {
                if (dy / ROW == 0)
                    highlight = first - 1;
                if (dy / ROW == visible - 1)
                    highlight = first + visible;
            } else {
                highlight = first + dy / ROW;
                select_row();
            }
        } else {
            if (e->x < left || e->x >= right)
                return DISPLAY_PASS;
            if (e->y >= height - 83 && e->y < height - 59 && e->x >= right - 61 &&
                display_changed()) {
                display_load();
                return DISPLAY_HANDLED;
            }
            for (int f = SIZE; f <= RATE; f++) {
                int dy = e->y - field_y(height, f);
                if (dy < 0 || dy >= FIELD)
                    continue;
                focus = f;
                activate();
                break;
            }
        }
    } else
        return DISPLAY_PASS;
    if (expanded) {
        int n = options(focus, 0, NULL);
        if (highlight < 0) highlight = 0;
        if (highlight >= n) highlight = n - 1;
        if (highlight < first) first = highlight;
        if (highlight >= first + rows(height)) first = highlight - rows(height) + 1;
    }
    return DISPLAY_HANDLED;
}
