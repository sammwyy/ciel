#include "display.h"
#include <ciel/string.h>

enum { SIZE, DEPTH, RATE, APPLY, ROW = 22, FIELD = 25, LABEL = 110 };
static const char *const labels[] = { "Resolution", "Colors", "Refresh rate" };
static ciel_display_modes_t list;
static ciel_display_mode_t pending;
static int focus, fit;
static ciel_combo_t combo;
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
    fit = ciel_ioctl(0, CIEL_IOCTL_DISPLAY_FIT, 0);
    if (fit < CIEL_FIT_UNAVAILABLE)
        fit = CIEL_FIT_UNAVAILABLE;
    pending = fit == CIEL_FIT_AUTO ? (ciel_display_mode_t){0} : list.current;
    focus = SIZE;
    combo.expanded = false;
    notice = NULL;
}

bool display_refresh(void)
{
    if (combo.expanded || display_changed())
        return false;
    ciel_system_info_t info;
    if (ciel_sysinfo(&info) || (info.screen_width == list.current.width &&
                               info.screen_height == list.current.height))
        return false;
    int field = focus;
    display_load();
    focus = field;
    return true;
}

/* Only list values compatible with the fields selected above this one. */
static int options(int field, int row, ciel_display_mode_t *out)
{
    int count = 0;
    if (field == SIZE && fit > CIEL_FIT_UNAVAILABLE) {
        if (out && !row)
            *out = (ciel_display_mode_t){0};
        count++;
    }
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
    options(focus, combo.highlight, &choice);
    /* Keep the previous depth if the new resolution offers it. */
    if (focus == SIZE && choice.width)
        for (unsigned i = 0; i < list.count; i++)
            if (same(list.modes[i], choice, 1) &&
                list.modes[i].bpp == (pending.width ? pending.bpp : list.current.bpp)) {
                choice = list.modes[i];
                break;
            }
    pending = choice;
    combo.expanded = false;
    notice = NULL;
}

static void format(char text[32], ciel_display_mode_t m, int field)
{
    if (!m.width) {
        ciel_strlcpy(text, (field == SIZE && fit > CIEL_FIT_UNAVAILABLE)
                           ? "Automatic (fit VM window)" : "Automatic", 32);
    } else if (field == SIZE) {
        ciel_u32(text, m.width);
        ciel_strlcpy(text + strlen(text), " x ", 4);
        ciel_u32(text + strlen(text), m.height);
        if (m.width * 9 == m.height * 16)
            ciel_strlcpy(text + strlen(text), " (16:9)", 9);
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

static ciel_combo_layout_t layout(int left, int w, int height)
{
    return (ciel_combo_layout_t){{left, field_y(height, focus), w, FIELD},
                                 options(focus, 0, NULL), rows(height)};
}

static void choice(int index, char *text, size_t size, void *context)
{
    (void)context;
    ciel_display_mode_t mode = pending;
    options(focus, index, &mode);
    char label[32];
    format(label, mode, focus);
    ciel_strlcpy(text, label, size);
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
        if (c->ty >= y + FIELD || c->ty + c->height <= y)
            continue;
        bool enabled = options(f, 0, NULL) > 1;
        format(text, pending, f);
        ciel_canvas_text(c, x, y + 6, LABEL, labels[f], t->foreground);
        ciel_canvas_combo(c, (ciel_box_t){left, y, w, FIELD}, text, enabled,
                          focus == f, combo.expanded && focus == f);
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
    if (combo.expanded)
        ciel_canvas_choices(c, layout(left, w, height), combo, choice, NULL);
}

void display_collapse(void) { combo.expanded = false; }

bool display_changed(void)
{
    return fit == CIEL_FIT_AUTO ? pending.width != 0 : !same(pending, list.current, 3);
}

bool display_apply(void)
{
    if (!display_changed())
        return true;
    int result = ciel_ioctl(0, CIEL_IOCTL_DISPLAY_APPLY, (unsigned)(uintptr_t)&pending);
    display_load();
    notice = result ? "Could not switch. Modes refreshed." : "Display settings applied";
    return !result;
}

static void activate(int left, int w, int height)
{
    int n = options(focus, 0, NULL);
    if (n < 2)
        return;
    int highlight = 0;
    for (int r = 0; r < n; r++) {
        ciel_display_mode_t m = pending;
        options(focus, r, &m);
        if (same(m, pending, focus + 1))
            highlight = r;
    }
    ciel_combo_open(&combo, layout(left, w, height), highlight);
}

enum display_action display_event(const ciel_gui_event_t *e, int x, int width, int height)
{
    int left = x + LABEL, right = x + width;
    if (e->type == CIEL_GUI_RESIZE) {
        display_collapse();
        return DISPLAY_PASS;
    }
    if (combo.expanded && !(e->type == CIEL_GUI_KEY && e->code == CIEL_KEY_TAB)) {
        if (ciel_combo_event(&combo, layout(left, right - left, height), e))
            select_row();
        return DISPLAY_HANDLED;
    }
    if (e->type == CIEL_GUI_KEY) {
        if (e->code == CIEL_KEY_TAB) {
            display_collapse();
            do {
                focus = (focus + ((e->mods & CIEL_MOD_SHIFT) ? 3 : 1)) % 4;
            } while (focus != APPLY && options(focus, 0, NULL) < 2);
        } else if (e->code == CIEL_KEY_ENTER || e->ch == ' ') {
            if (focus == APPLY)
                return DISPLAY_APPLY;
            activate(left, right - left, height);
        } else if (e->code == CIEL_KEY_DOWN || e->code == CIEL_KEY_UP) {
            if (focus != APPLY)
                activate(left, right - left, height);
        } else
            return DISPLAY_PASS;
    } else if (e->type == CIEL_GUI_MOUSE && e->code == CIEL_GUI_MOUSE_LEFT) {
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
            activate(left, right - left, height);
            break;
        }
    } else
        return DISPLAY_PASS;
    return DISPLAY_HANDLED;
}
