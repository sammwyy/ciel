#include "internal.h"
#include <ciel/lib/printf.h>

#define SWITCHER_MAX 16
#define TILE_W       96
#define TILE_H       80
#define TILE_GAP     10
#define PAD_X        18
#define HEADER_H     30
#define BODY_PAD_Y   14
#define FOOTER_H     34
#define SHADOW_PAD   8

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

static rect_t expose_bounds(rect_t r)
{
    return rect_make(r.x - SHADOW_PAD, r.y - SHADOW_PAD,
                     r.w + SHADOW_PAD * 2, r.h + SHADOW_PAD * 2);
}

static void compute_rect(void)
{
    size_t cols = count > 6 ? 6 : count;
    size_t rows = (count + cols - 1) / cols;
    int w = MAX(300, PAD_X * 2 + (int)cols * TILE_W + (int)(cols - 1) * TILE_GAP);
    int h = HEADER_H + BODY_PAD_Y * 2 + (int)rows * TILE_H +
            (int)(rows - 1) * TILE_GAP + FOOTER_H;
    rect_t space = wm_workspace();
    panel_rect = rect_make(space.x + (space.w - w) / 2,
                           space.y + (space.h - h) / 2, w, h);
}

static void close_switcher(bool commit)
{
    if (!active)
        return;
    window_t *target = (commit && selected < count && window_alive(list[selected]))
                           ? list[selected] : NULL;
    active = false;
    count = 0;
    wm_expose_rect(expose_bounds(panel_rect));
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
            if (wm_in_taskbar(w))
                list[count++] = w;
        if (count < 2)
            return false;
        shell_popup_close();
        if (shell_menu_visible())
            shell_menu_toggle();
        selected = (ev->mods & KMOD_SHIFT) ? count - 1 : 1;
        active = true;
        compute_rect();
        wm_expose_rect(expose_bounds(panel_rect));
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
        wm_expose_rect(expose_bounds(panel_rect));
        return true;
    }
    if (ev->code == KEY_LEFT || ev->code == KEY_UP) {
        selected = (selected + count - 1) % count;
        wm_expose_rect(expose_bounds(panel_rect));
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
    int gy = panel_rect.y + HEADER_H + BODY_PAD_Y;
    for (size_t i = 0; i < count; i++) {
        rect_t t = rect_make(gx + (int)(i % cols) * (TILE_W + TILE_GAP),
                             gy + (int)(i / cols) * (TILE_H + TILE_GAP),
                             TILE_W, TILE_H);
        if (rect_contains(t, ev->x, ev->y)) {
            if (selected != i) {
                selected = i;
                wm_expose_rect(expose_bounds(panel_rect));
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

    gfx_drop_shadow(r, 5, 110);
    gfx_fill_rect(r.x, r.y, r.w, r.h, COLOR_PANEL);
    gfx_rect(r.x, r.y, r.w, r.h, desktop_colors->frame);

    /* Subtle title header */
    gfx_gradient_v(r.x + 1, r.y + 1, r.w - 2, HEADER_H - 1,
                   COLOR_TITLE_ACTIVE, desktop_colors->title_base);
    gfx_hline(r.x + 1, r.y + 1, r.w - 2, desktop_colors->gloss);
    gfx_text_bold(r.x + 14, r.y + (HEADER_H - FONT_H) / 2,
                  "Switch Window", COLOR_ACCENT_TEXT);
    char badge[20];
    ksnprintf(badge, sizeof(badge), "%u / %u", (unsigned)(selected + 1), (unsigned)count);
    gfx_text(r.x + r.w - gfx_text_width(badge) - 14,
             r.y + (HEADER_H - FONT_H) / 2, badge, COLOR_ACCENT_TEXT);

    size_t cols = count > 6 ? 6 : count;
    int grid_w = (int)cols * TILE_W + (int)(cols - 1) * TILE_GAP;
    int gx = r.x + (r.w - grid_w) / 2;
    int gy = r.y + HEADER_H + BODY_PAD_Y;

    for (size_t i = 0; i < count; i++) {
        window_t *w = list[i];
        if (!window_alive(w))
            continue;
        rect_t t = rect_make(gx + (int)(i % cols) * (TILE_W + TILE_GAP),
                             gy + (int)(i / cols) * (TILE_H + TILE_GAP),
                             TILE_W, TILE_H);
        bool sel = (i == selected);
        if (sel) {
            gfx_gradient_v(t.x + 1, t.y + 1, t.w - 2, t.h - 2,
                           COLOR_ACCENT, COLOR_ACCENT_DARK);
            gfx_rect(t.x, t.y, t.w, t.h, desktop_colors->frame);
            gfx_rect(t.x + 1, t.y + 1, t.w - 2, t.h - 2, desktop_colors->gloss);
        } else {
            gfx_fill_rect(t.x, t.y, t.w, t.h, COLOR_PANEL_LIGHT);
            gfx_rect(t.x, t.y, t.w, t.h, COLOR_BORDER);
        }

        int ix = t.x + (t.w - 32) / 2;
        int iy = t.y + 12;
        if (!w->icon_name || !widget_icon_name(ix, iy, 32, w->icon_name))
            widget_icon(ix, iy, 32, ICON_APP);

        if (w->minimized) {
            gfx_blend_rect(t.x + t.w - 16, t.y + 6, 10, 10,
                           sel ? COLOR_ACCENT_TEXT : COLOR_TEXT_DIM, 160);
            gfx_hline(t.x + t.w - 14, t.y + 12, 6, sel ? COLOR_ACCENT_DARK : COLOR_PANEL_LIGHT);
        }

        /* Short label inside tile */
        gfx_clip_push(rect_make(t.x + 6, t.y + 50, t.w - 12, 20));
        int lw = gfx_text_width(w->title);
        int lx = lw < t.w - 12 ? t.x + (t.w - lw) / 2 : t.x + 6;
        gfx_text(lx, t.y + 52, w->title, sel ? COLOR_ACCENT_TEXT : COLOR_TEXT);
        gfx_clip_pop();
    }

    int fy = r.y + r.h - FOOTER_H;
    gfx_fill_rect(r.x + 1, fy, r.w - 2, FOOTER_H - 1, COLOR_WINDOW_BG);
    gfx_hline(r.x + 1, fy, r.w - 2, COLOR_BORDER);
    if (selected < count && window_alive(list[selected])) {
        const char *title = list[selected]->title;
        int tw = gfx_text_bold_width(title);
        gfx_clip_push(rect_make(r.x + 14, fy + 2, r.w - 28, FOOTER_H - 4));
        gfx_text_bold(r.x + MAX(14, (r.w - tw) / 2), fy + (FOOTER_H - FONT_H) / 2,
                      title, COLOR_TEXT);
        gfx_clip_pop();
    }
}
