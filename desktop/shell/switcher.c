#include "internal.h"

#define SWITCHER_MAX 16
#define TILE_W       68
#define TILE_H       64
#define TILE_GAP     8
#define PAD_X        14
#define PAD_Y        12
#define FOOTER_H     28

static bool      active;
static window_t *list[SWITCHER_MAX];
static size_t    count;
static size_t    selected;
static rect_t    panel_rect;

static bool window_alive(window_t *target)
{
    for (window_t *w = wm_top(); w; w = w->below)
        if (w == target)
            return true;
    return false;
}

static void compute_rect(void)
{
    size_t cols = count > 6 ? 6 : count;
    size_t rows = (count + cols - 1) / cols;
    int w = MAX(240, PAD_X * 2 + (int)cols * TILE_W + (int)(cols - 1) * TILE_GAP);
    int h = PAD_Y * 2 + (int)rows * TILE_H + (int)(rows - 1) * TILE_GAP + FOOTER_H;
    rect_t space = wm_workspace();
    panel_rect = rect_make((space.w - w) / 2, (space.h - h) / 2, w, h);
}

static void close_switcher(bool commit)
{
    if (!active)
        return;
    window_t *target = (commit && selected < count && window_alive(list[selected]))
                           ? list[selected] : NULL;
    active = false;
    count = 0;
    wm_expose_rect(panel_rect);
    if (target) {
        wm_focus(target);
        shell_damage.taskbar = true;
    }
}

bool shell_switcher_active(void)
{
    return active;
}

bool shell_switcher_key(const key_event_t *ev)
{
    bool alt_tab = (ev->mods & KMOD_ALT) && ev->code == KEY_TAB;
    if (!active) {
        if (!alt_tab)
            return false;
        count = 0;
        for (window_t *w = wm_top(); w && count < SWITCHER_MAX; w = w->below)
            list[count++] = w;
        if (count < 2)
            return false;
        shell_popup_close();
        if (shell_menu_visible())
            shell_menu_toggle();
        selected = (ev->mods & KMOD_SHIFT) ? count - 1 : 1;
        active = true;
        compute_rect();
        wm_expose_rect(panel_rect);
        return true;
    }

    if (ev->code == KEY_ESCAPE) {
        close_switcher(false);
        return true;
    }
    if (ev->code == KEY_ENTER) {
        close_switcher(true);
        return true;
    }
    if (alt_tab || ev->code == KEY_TAB || ev->code == KEY_RIGHT || ev->code == KEY_DOWN) {
        if (ev->mods & KMOD_SHIFT)
            selected = (selected + count - 1) % count;
        else
            selected = (selected + 1) % count;
        wm_expose_rect(panel_rect);
        return true;
    }
    if (ev->code == KEY_LEFT || ev->code == KEY_UP) {
        selected = (selected + count - 1) % count;
        wm_expose_rect(panel_rect);
        return true;
    }
    return true;
}

bool shell_switcher_mouse(const mouse_event_t *ev)
{
    if (!active)
        return false;
    if (!rect_contains(panel_rect, ev->x, ev->y)) {
        if (ev->pressed)
            close_switcher(false);
        return true;
    }
    size_t cols = count > 6 ? 6 : count;
    int grid_w = (int)cols * TILE_W + (int)(cols - 1) * TILE_GAP;
    int gx = panel_rect.x + (panel_rect.w - grid_w) / 2;
    int gy = panel_rect.y + PAD_Y;
    for (size_t i = 0; i < count; i++) {
        rect_t t = rect_make(gx + (int)(i % cols) * (TILE_W + TILE_GAP),
                             gy + (int)(i / cols) * (TILE_H + TILE_GAP),
                             TILE_W, TILE_H);
        if (rect_contains(t, ev->x, ev->y)) {
            if (selected != i) {
                selected = i;
                wm_expose_rect(panel_rect);
            }
            if (ev->pressed & MOUSE_LEFT)
                close_switcher(true);
            return true;
        }
    }
    return true;
}

bool shell_switcher_tick(void)
{
    if (!active)
        return false;
    if (!(keyboard_mods() & KMOD_ALT)) {
        close_switcher(true);
        return true;
    }
    return false;
}

void shell_draw_switcher(void)
{
    if (!active || !count)
        return;
    shell_damage.overlay_visible = true;
    rect_t r = panel_rect;
    gfx_clip_reset();
    widget_panel(r, COLOR_PANEL, desktop_colors->frame);
    gfx_hline(r.x + 1, r.y + 1, r.w - 2, COLOR_PANEL_LIGHT);

    size_t cols = count > 6 ? 6 : count;
    int grid_w = (int)cols * TILE_W + (int)(cols - 1) * TILE_GAP;
    int gx = r.x + (r.w - grid_w) / 2;
    int gy = r.y + PAD_Y;

    for (size_t i = 0; i < count; i++) {
        window_t *w = list[i];
        if (!window_alive(w))
            continue;
        rect_t t = rect_make(gx + (int)(i % cols) * (TILE_W + TILE_GAP),
                             gy + (int)(i / cols) * (TILE_H + TILE_GAP),
                             TILE_W, TILE_H);
        if (i == selected) {
            shell_draw_glossy_pill(t, desktop_colors->bevel, desktop_colors->button,
                                   COLOR_PANEL_LIGHT, COLOR_ACCENT_DARK);
        } else {
            gfx_fill_rect(t.x, t.y, t.w, t.h, COLOR_PANEL_LIGHT);
            gfx_rect(t.x, t.y, t.w, t.h, COLOR_BORDER);
        }
        int ix = t.x + (t.w - 32) / 2;
        int iy = t.y + (t.h - 32) / 2 - 4;
        if (!w->icon_name || !widget_icon_name(ix, iy, 32, w->icon_name))
            widget_icon(ix, iy, 32, ICON_APP);
        if (w->minimized) {
            gfx_fill_rect(t.x + 4, t.y + t.h - 14, t.w - 8, 10, COLOR_PANEL);
            gfx_text(t.x + (t.w - gfx_text_width("min")) / 2, t.y + t.h - 16,
                     "min", COLOR_TEXT_DIM);
        }
    }

    int fy = r.y + r.h - FOOTER_H;
    gfx_hline(r.x + 10, fy, r.w - 20, COLOR_BORDER);
    gfx_hline(r.x + 10, fy + 1, r.w - 20, COLOR_PANEL_LIGHT);
    if (selected < count && window_alive(list[selected])) {
        const char *title = list[selected]->title;
        int tw = gfx_text_bold_width(title);
        gfx_clip_push(rect_make(r.x + 10, fy + 2, r.w - 20, FOOTER_H - 4));
        gfx_text_bold(r.x + MAX(12, (r.w - tw) / 2), fy + (FOOTER_H - FONT_H) / 2 + 1,
                      title, COLOR_TEXT_DARK);
        gfx_clip_pop();
    }
}
