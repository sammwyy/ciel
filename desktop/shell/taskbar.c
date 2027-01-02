#include "internal.h"

#define START_BUTTON_W  78

#define QUICK_ITEM_W    24
#define WS_BUTTON_W     18
#define WS_GAP          2
#define WS_GROUP_W      (WM_WORKSPACES * WS_BUTTON_W + (WM_WORKSPACES - 1) * WS_GAP)
#define WS_START_X      (START_BUTTON_W + 18 + (quick_visible() ? (int)shell_quick_count() * QUICK_ITEM_W + 10 : 0))
#define TASK_START_X    (WS_START_X + WS_GROUP_W + 12)
#define TASK_BUTTON_W   148
#define TASK_ICON_W     30
#define TASK_MIN_STEP   26
#define TASK_ARROW_W    20

/* Scroll offset over the stable creation-ordered window list. */
static size_t task_offset;
static bool taskbar_revealed;

/* Taskbar */

static bool autohide_enabled(void)
{
    return (preferences_ux() & CIEL_UX_TASKBAR_AUTOHIDE) != 0;
}

bool shell_taskbar_hidden(void)
{
    if (!autohide_enabled())
        return false;
    if (shell_menu_visible() || shell_popup_current() != POPUP_NONE)
        return false;
    return !taskbar_revealed;
}

void shell_taskbar_sync_autohide(void)
{
    if (!autohide_enabled())
        taskbar_revealed = false;
    wm_set_taskbar_reserved(autohide_enabled() ? 2 : TASKBAR_HEIGHT);
}

void shell_taskbar_autohide_update(int x, int y)
{
    (void)x;
    if (!autohide_enabled())
        return;
    int h = gfx_height();
    bool want = taskbar_revealed
        ? (y >= h - TASKBAR_HEIGHT - 2)
        : (y >= h - 4);
    if (shell_menu_visible() || shell_popup_current() != POPUP_NONE)
        want = true;
    if (want != taskbar_revealed) {
        taskbar_revealed = want;
        if (!want)
            wm_expose_rect(rect_make(0, h - TASKBAR_HEIGHT, gfx_width(), TASKBAR_HEIGHT));
        shell_damage.taskbar = true;
    }
}

size_t shell_quick_count(void)
{
    return preferences_pinned_count();
}

static bool quick_visible(void)
{
    return !(preferences_shell() & CIEL_HIDE_QUICK) && shell_quick_count() > 0;
}

static rect_t ws_button_rect(unsigned index)
{
    rect_t bar = shell_taskbar_rect();
    int x = WS_START_X + (int)index * (WS_BUTTON_W + WS_GAP);
    return rect_make(x, bar.y + 4, WS_BUTTON_W, TASKBAR_HEIGHT - 8);
}

static bool icons_only(void)
{
    return (preferences_ux() & CIEL_UX_TASKBAR_ICONS_ONLY) != 0;
}

static size_t task_capacity(void)
{
    size_t total = wm_taskbar_count();
    int step = icons_only() ? (TASK_ICON_W + 4) : TASK_MIN_STEP;
    int available = gfx_width() - TASK_START_X - shell_tray_width() - 8;
    if (available >= (int)total * step)
        return total;
    return MAX(1, (available - 2 * TASK_ARROW_W) / step);
}

rect_t shell_taskbar_rect(void)
{
    return rect_make(0, gfx_height() - TASKBAR_HEIGHT, gfx_width(),
                     TASKBAR_HEIGHT);
}

rect_t shell_start_button_rect(void)
{
    rect_t bar = shell_taskbar_rect();
    return rect_make(bar.x + 3, bar.y + 3, START_BUTTON_W,
                     TASKBAR_HEIGHT - 6);
}

rect_t shell_quick_button_rect(size_t index)
{
    if (!quick_visible() || index >= shell_quick_count())
        return rect_make(0, 0, 0, 0);
    rect_t bar = shell_taskbar_rect();
    int x = START_BUTTON_W + 18 + (int)index * QUICK_ITEM_W;
    return rect_make(x, bar.y + 4, QUICK_ITEM_W - 2, TASKBAR_HEIGHT - 8);
}

rect_t shell_task_button_rect(size_t index)
{
    rect_t bar   = shell_taskbar_rect();
    int    start = TASK_START_X;
    int    width = icons_only() ? TASK_ICON_W : TASK_BUTTON_W;
    int    avail = bar.w - start - shell_tray_width() - 8;
    size_t total = wm_taskbar_count();
    size_t count = task_capacity();
    if (count < total) {
        size_t first = total - count - MIN(task_offset, total - count);
        if (index < first || index >= first + count)
            return (rect_t){0};
        index -= first;
        start += TASK_ARROW_W;
        avail -= 2 * TASK_ARROW_W;
    }
    if (count)
        width = MIN(width, avail / (int)count - 4);
    return rect_make(start + (int)index * (width + 4), bar.y + 4, width,
                     TASKBAR_HEIGHT - 8);
}

static rect_t task_arrow(bool right)
{
    int x = right ? gfx_width() - shell_tray_width() - 8 - TASK_ARROW_W : TASK_START_X;
    return rect_make(x, shell_taskbar_rect().y + 4, TASK_ARROW_W - 2, TASKBAR_HEIGHT - 8);
}

/* Rounded 2px early-2000s glossy pill button with soft AA corners. */
void shell_draw_glossy_pill(rect_t r, color_t top, color_t bot,
                            color_t shine, color_t border)
{
    if (r.w < 4 || r.h < 4)
        return;
    gfx_gradient_v(r.x + 1, r.y + 1, r.w - 2, r.h - 2, top, bot);
    gfx_hline(r.x + 2, r.y + 1, r.w - 4, shine);
    gfx_hline(r.x + 2, r.y, r.w - 4, border);
    gfx_hline(r.x + 2, r.y + r.h - 1, r.w - 4, border);
    gfx_vline(r.x, r.y + 2, r.h - 4, border);
    gfx_vline(r.x + r.w - 1, r.y + 2, r.h - 4, border);
    gfx_pixel(r.x + 1, r.y + 1, border);
    gfx_pixel(r.x + r.w - 2, r.y + 1, border);
    gfx_pixel(r.x + 1, r.y + r.h - 2, border);
    gfx_pixel(r.x + r.w - 2, r.y + r.h - 2, border);
    gfx_blend_pixel(r.x + 1, r.y, border, 90);
    gfx_blend_pixel(r.x, r.y + 1, border, 90);
    gfx_blend_pixel(r.x + r.w - 2, r.y, border, 90);
    gfx_blend_pixel(r.x + r.w - 1, r.y + 1, border, 90);
    gfx_blend_pixel(r.x + 1, r.y + r.h - 1, border, 90);
    gfx_blend_pixel(r.x, r.y + r.h - 2, border, 90);
    gfx_blend_pixel(r.x + r.w - 2, r.y + r.h - 1, border, 90);
    gfx_blend_pixel(r.x + r.w - 1, r.y + r.h - 2, border, 90);
}

void shell_draw_bevel_divider(int x, int y, int h)
{
    gfx_vline(x, y, h, COLOR_BORDER);
    gfx_vline(x + 1, y, h, COLOR_PANEL_LIGHT);
}

static void draw_grip_dots(int x, int y)
{
    for (int row = 0; row < 4; row++) {
        for (int col = 0; col < 2; col++) {
            int dx = x + col * 4;
            int dy = y + row * 4;
            gfx_pixel(dx, dy, COLOR_TEXT_DIM);
            gfx_pixel(dx + 1, dy + 1, COLOR_PANEL_LIGHT);
        }
    }
}

void shell_draw_taskbar(void)
{
    if (shell_taskbar_hidden()) {
        int h = gfx_height();
        gfx_clip_reset();
        gfx_hline(0, h - 2, gfx_width(), COLOR_BORDER);
        gfx_hline(0, h - 1, gfx_width(), desktop_colors->frame);
        shell_damage.taskbar = false;
        return;
    }
    rect_t bar = shell_taskbar_rect();

    gfx_clip_reset();
    gfx_clip_push(bar);

    const desktop_palette_t *t = desktop_colors;
    bool dark = desktop_dark_mode();
    color_t pill_shine = dark ? t->bevel : COLOR_ACCENT_TEXT;
    color_t active_shine = dark ? t->frame : COLOR_PANEL_LIGHT;
    int mid = bar.h / 2;
    gfx_gradient_v(bar.x, bar.y + 2, bar.w, mid - 2, COLOR_PANEL, t->bar_top);
    gfx_gradient_v(bar.x, bar.y + mid, bar.w, bar.h - mid - 1,
                   t->bar_middle, t->bar_bottom);
    gfx_hline(bar.x, bar.y, bar.w, dark ? COLOR_BORDER : COLOR_ACCENT);
    gfx_hline(bar.x, bar.y + 1, bar.w, dark ? t->bar_top : COLOR_PANEL_LIGHT);
    gfx_hline(bar.x, bar.y + bar.h - 1, bar.w, COLOR_BORDER);

    /* Glossy Start button with Ciel swallow emblem */
    rect_t start = shell_start_button_rect();
    if (shell_menu_visible()) {
        shell_draw_glossy_pill(start, COLOR_SELECTION, t->frame, t->gloss, t->shadow);
        widget_icon_name(start.x + 6, start.y + (start.h - 16) / 2, 16,
                         "ciel_white");
    } else if (dark) {
        shell_draw_glossy_pill(start, t->bevel, t->bar_bottom, t->frame, t->title);
        gfx_gradient_v(start.x + 2, start.y + start.h / 2, start.w - 4,
                       start.h - start.h / 2 - 1,
                       t->button, t->bar_bottom);
        widget_icon_name(start.x + 6, start.y + (start.h - 16) / 2, 16,
                         "ciel_white");
    } else {
        shell_draw_glossy_pill(start, COLOR_PANEL_LIGHT, t->button, COLOR_ACCENT_TEXT, t->title);
        gfx_gradient_v(start.x + 2, start.y + start.h / 2, start.w - 4,
                       start.h - start.h / 2 - 1,
                       t->bevel, t->button);
        widget_icon(start.x + 6, start.y + (start.h - 16) / 2, 16, ICON_CIEL);
    }
    gfx_text_bold(start.x + 27, start.y + (start.h - FONT_H) / 2, "Start",
                  shell_menu_visible() ? COLOR_ACCENT_TEXT : COLOR_TEXT_DARK);

    /* Early-2000s grip dots + Pinned Quick Launch icons + divider */
    size_t qcount = quick_visible() ? shell_quick_count() : 0;
    if (qcount)
        draw_grip_dots(start.x + start.w + 5, bar.y + 7);
    for (size_t i = 0; i < qcount; i++) {
        rect_t q = shell_quick_button_rect(i);
        const char *id = preferences_pinned_at(i);
        const app_entry_t *app = id ? catalog_find(id) : NULL;
        int ix = q.x + (q.w - 16) / 2;
        int iy = q.y + (q.h - 16) / 2;
        if (app)
            app_icon_draw(ix, iy, 16, app);
        else
            widget_icon(ix, iy, 16, ICON_APP);
    }
    if (qcount)
        shell_draw_bevel_divider(WS_START_X - 6, bar.y + 5, bar.h - 10);

    /* Compact 4-workspace switcher [1][2][3][4] */
    unsigned cur_ws = wm_workspace_index();
    for (unsigned ws = 0; ws < WM_WORKSPACES; ws++) {
        rect_t wr = ws_button_rect(ws);
        bool active_ws = (ws == cur_ws);
        if (active_ws)
            shell_draw_glossy_pill(wr, COLOR_SELECTION, t->frame, t->gloss, t->shadow);
        else
            shell_draw_glossy_pill(wr, dark ? t->bar_top : COLOR_PANEL_LIGHT, COLOR_PANEL,
                                   pill_shine, COLOR_BORDER);
        char digit[2] = {(char)('1' + ws), '\0'};
        widget_text_centered(wr, digit,
                             active_ws ? COLOR_ACCENT_TEXT :
                             wm_workspace_has_windows(ws) ? COLOR_TEXT_DARK : COLOR_TEXT_DIM);
        if (!active_ws && wm_workspace_has_windows(ws))
            gfx_fill_rect(wr.x + wr.w / 2 - 2, wr.y + wr.h - 3, 4, 2, COLOR_ACCENT);
    }
    shell_draw_bevel_divider(TASK_START_X - 6, bar.y + 5, bar.h - 10);

    /* One rounded glossy button per window in stable creation order. */
    window_t *focused = wm_focused();
    size_t total = wm_taskbar_count();
    size_t overflow = total - task_capacity();
    task_offset = MIN(task_offset, overflow);
    if (overflow) {
        for (int i = 0; i < 2; i++) {
            rect_t arrow = task_arrow(i);
            shell_draw_glossy_pill(arrow, dark ? t->bar_top : COLOR_PANEL_LIGHT, COLOR_PANEL,
                                   pill_shine, COLOR_BORDER);
            bool enabled = i ? task_offset > 0 : task_offset < overflow;
            widget_text_centered(arrow, i ? ">" : "<", enabled ? COLOR_TEXT_DARK : COLOR_TEXT_DIM);
        }
    }
    bool compact_mode = icons_only();
    size_t    index   = 0;
    for (window_t *w = wm_order_first(); w; w = w->order_next) {
        if (!wm_in_taskbar(w))
            continue;
        rect_t r = shell_task_button_rect(index++);
        if (!r.w)
            continue;
        bool active = (w == focused) && !w->minimized;
        if (active)
            shell_draw_glossy_pill(r, t->bevel, t->button, active_shine, t->title);
        else
            shell_draw_glossy_pill(r, dark ? t->bar_top : COLOR_PANEL_LIGHT, COLOR_PANEL,
                                   pill_shine, COLOR_BORDER);
        bool compact = compact_mode || r.w < 62;
        int x = r.x + (compact ? (r.w - 16) / 2 : 5);
        int iy = r.y + (r.h - 16) / 2;
        if (!w->icon_name || !widget_icon_name(x, iy, 16, w->icon_name))
            widget_icon(x, iy, 16, ICON_APP);
        if (compact) {
            if (active)
                gfx_fill_rect(r.x + 5, r.y + r.h - 3, r.w - 10, 2, COLOR_ACCENT);
            else if (!w->minimized)
                gfx_fill_rect(r.x + r.w / 2 - 3, r.y + r.h - 3, 6, 2, COLOR_TEXT_DIM);
            continue;
        }

        gfx_clip_push(rect_make(r.x + 25, r.y, r.w - 30, r.h));
        if (active)
            gfx_text_bold(r.x + 26, r.y + (r.h - FONT_H) / 2, w->title, COLOR_TEXT_DARK);
        else
            gfx_text(r.x + 26, r.y + (r.h - FONT_H) / 2, w->title,
                     w->minimized ? COLOR_TEXT_DIM : COLOR_TEXT_DARK);
        gfx_clip_pop();
    }

    shell_draw_tray();
    gfx_clip_pop();
    shell_damage.taskbar = false;
}

bool shell_handle_taskbar_click(const mouse_event_t *ev)
{
    for (int i = 0; i < TRAY_COUNT; i++)
        if (rect_contains(shell_tray_item_rect((tray_item_t)i), ev->x, ev->y)) {
            shell_handle_tray_click(ev, (tray_item_t)i);
            return true;
        }
    size_t total = wm_taskbar_count();
    size_t capacity = task_capacity();
    if (capacity < total && ev->x >= TASK_START_X &&
        ev->x < gfx_width() - shell_tray_width() - 8) {
        bool prev = rect_contains(task_arrow(false), ev->x, ev->y);
        bool next = rect_contains(task_arrow(true), ev->x, ev->y);
        if (ev->wheel || ((prev || next) && (ev->pressed & MOUSE_LEFT))) {
            if (ev->wheel ? ev->wheel > 0 : prev)
                task_offset = MIN(task_offset + capacity, total - capacity);
            else
                task_offset = task_offset > capacity ? task_offset - capacity : 0;
            shell_damage.taskbar = true;
            return true;
        }
    }
    if (!ev->pressed)
        return true;

    if (rect_contains(shell_start_button_rect(), ev->x, ev->y)) {
        if (ev->pressed & MOUSE_LEFT)
            shell_menu_toggle();
        return true;
    }

    size_t qcount = quick_visible() ? shell_quick_count() : 0;
    for (size_t i = 0; i < qcount; i++) {
        if (rect_contains(shell_quick_button_rect(i), ev->x, ev->y)) {
            const char *id = preferences_pinned_at(i);
            if (!id)
                return true;
            if (ev->pressed & MOUSE_LEFT)
                shell_launch_id(id);
            else if (ev->pressed & MOUSE_RIGHT)
                shell_open_app_menu(ev->x, shell_taskbar_rect().y - 1, id);
            return true;
        }
    }

    /* Workspace switcher clicks and wheel */
    if (ev->x >= WS_START_X && ev->x < WS_START_X + WS_GROUP_W) {
        if (ev->wheel) {
            unsigned ws = (wm_workspace_index() + (ev->wheel < 0 ? 1u : WM_WORKSPACES - 1u)) % WM_WORKSPACES;
            wm_workspace_switch(ws);
            shell_damage.taskbar = true;
            return true;
        }
        if (ev->pressed & MOUSE_LEFT) {
            for (unsigned ws = 0; ws < WM_WORKSPACES; ws++) {
                if (rect_contains(ws_button_rect(ws), ev->x, ev->y)) {
                    wm_workspace_switch(ws);
                    shell_damage.taskbar = true;
                    return true;
                }
            }
        }
    }

    size_t index = 0;
    for (window_t *w = wm_order_first(); w; w = w->order_next) {
        if (!wm_in_taskbar(w))
            continue;
        rect_t r = shell_task_button_rect(index++);
        if (!rect_contains(r, ev->x, ev->y))
            continue;
        if (ev->pressed & MOUSE_RIGHT) {
            shell_open_window_menu(ev->x, shell_taskbar_rect().y - 1, w);
        } else if (ev->pressed & MOUSE_MIDDLE) {
            wm_request_close(w);
        } else if (ev->pressed & MOUSE_LEFT) {
            if (w == wm_focused() && !w->minimized)
                wm_toggle_minimize(w);
            else
                wm_focus(w);
        }
        shell_damage.taskbar = true;
        return true;
    }
    if (ev->pressed & MOUSE_RIGHT)
        shell_open_tray_menu(ev->x, shell_taskbar_rect().y - 1);
    return true;
}

const char *shell_quick_label(size_t index)
{
    const char *id = preferences_pinned_at(index);
    const app_entry_t *app = id ? catalog_find(id) : NULL;
    return app ? app->name : (id ? id : "");
}
