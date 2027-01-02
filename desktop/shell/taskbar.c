#include "internal.h"

#define START_BUTTON_W       78
#define START_ICON_W         32
#define QUICK_ITEM_W         24
#define WS_BUTTON_W          18
#define WS_GAP               2
#define WS_GROUP_W           (WM_WORKSPACES * WS_BUTTON_W + (WM_WORKSPACES - 1) * WS_GAP)
#define DIVIDER_W            10
#define SPACER_W             18
#define SHOW_DESK_W          24
#define ZONE_GAP             4
#define TASK_BUTTON_W        148
#define TASK_ICON_W          30
#define TASK_MIN_STEP        26
#define TASK_ARROW_W         20

/* Scroll offset over the stable creation-ordered window list. */
static size_t task_offset;
static bool taskbar_revealed;

typedef struct {
    rect_t bar;
    rect_t slot[CIEL_TB_MAX_ITEMS];
    rect_t start, pinned, workspaces, tasks, tray, show_desk;
    bool has_start, has_pinned, has_workspaces, has_tasks, has_tray, has_show_desk;
    uint8_t tasks_zone;
} tb_computed_t;

int shell_taskbar_height(void)
{
    uint32_t f = preferences_taskbar()->flags;
    if (f & CIEL_TB_FLAG_COMPACT_HEIGHT)
        return 26;
    if (f & CIEL_TB_FLAG_TALL_HEIGHT)
        return 36;
    return TASKBAR_HEIGHT;
}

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
    wm_set_taskbar_reserved(autohide_enabled() ? 2 : shell_taskbar_height());
}

void shell_taskbar_autohide_update(int x, int y)
{
    (void)x;
    if (!autohide_enabled())
        return;
    int h = gfx_height();
    int bh = shell_taskbar_height();
    bool want = taskbar_revealed ? (y >= h - bh - 2) : (y >= h - 4);
    if (shell_menu_visible() || shell_popup_current() != POPUP_NONE)
        want = true;
    if (want != taskbar_revealed) {
        taskbar_revealed = want;
        if (!want)
            wm_expose_rect(rect_make(0, h - bh, gfx_width(), bh));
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

static bool workspaces_visible(void)
{
    return !(preferences_taskbar()->flags & CIEL_TB_FLAG_HIDE_WORKSPACES);
}

static bool icons_only(void)
{
    return (preferences_ux() & CIEL_UX_TASKBAR_ICONS_ONLY) != 0;
}

rect_t shell_taskbar_rect(void)
{
    int bh = shell_taskbar_height();
    return rect_make(0, gfx_height() - bh, gfx_width(), bh);
}

static int slot_fixed_width(uint8_t kind)
{
    uint32_t f = preferences_taskbar()->flags;
    switch (kind) {
    case CIEL_TB_ITEM_START:
        return (f & CIEL_TB_FLAG_HIDE_START_TEXT) ? START_ICON_W : START_BUTTON_W;
    case CIEL_TB_ITEM_PINNED:
        return quick_visible() ? (int)shell_quick_count() * QUICK_ITEM_W + 2 : 0;
    case CIEL_TB_ITEM_WORKSPACES:
        return workspaces_visible() ? WS_GROUP_W : 0;
    case CIEL_TB_ITEM_TRAY:
        return shell_tray_width();
    case CIEL_TB_ITEM_DIVIDER:
        return DIVIDER_W;
    case CIEL_TB_ITEM_SPACER:
        return SPACER_W;
    case CIEL_TB_ITEM_SHOW_DESK:
        return SHOW_DESK_W;
    default:
        return 0;
    }
}

static void compute_layout(tb_computed_t *out)
{
    memset(out, 0, sizeof(*out));
    out->bar = shell_taskbar_rect();
    const ciel_taskbar_layout_t *cfg = preferences_taskbar();
    int bw = out->bar.w, by = out->bar.y, bh = out->bar.h;

    int fixed_w[3] = {0, 0, 0};
    int count_z[3] = {0, 0, 0};
    int tasks_idx = -1;
    uint8_t tasks_zone = CIEL_TB_ZONE_LEFT;

    for (uint32_t i = 0; i < cfg->count && i < CIEL_TB_MAX_ITEMS; i++) {
        uint8_t k = cfg->items[i].kind;
        uint8_t z = cfg->items[i].zone < 3 ? cfg->items[i].zone : 0;
        if (k == CIEL_TB_ITEM_TASKS) {
            tasks_idx = (int)i;
            tasks_zone = z;
            out->has_tasks = true;
            out->tasks_zone = z;
            continue;
        }
        int w = slot_fixed_width(k);
        if (w <= 0)
            continue;
        if (count_z[z] > 0)
            fixed_w[z] += ZONE_GAP;
        fixed_w[z] += w;
        count_z[z]++;
    }

    int pad_l = 4, pad_r = 4;
    int tasks_w = 0;
    if (tasks_idx >= 0) {
        size_t total = wm_taskbar_count();
        int pref_step = icons_only() ? (TASK_ICON_W + 4) : (TASK_BUTTON_W + 4);
        int natural = total ? (int)total * pref_step : 0;
        int extra_gap = count_z[tasks_zone] > 0 ? ZONE_GAP : 0;
        int avail = bw - pad_l - pad_r - fixed_w[0] - fixed_w[1] - fixed_w[2] - extra_gap - 12;
        if (avail < 0) avail = 0;
        if (tasks_zone == CIEL_TB_ZONE_CENTER) {
            tasks_w = MIN(natural, avail);
        } else {
            tasks_w = avail;
        }
    }

    int zone_total[3] = {fixed_w[0], fixed_w[1], fixed_w[2]};
    if (tasks_idx >= 0 && tasks_w > 0) {
        if (count_z[tasks_zone] > 0)
            zone_total[tasks_zone] += ZONE_GAP;
        zone_total[tasks_zone] += tasks_w;
    }

    int zone_x[3];
    zone_x[CIEL_TB_ZONE_LEFT] = pad_l;
    zone_x[CIEL_TB_ZONE_RIGHT] = MAX(pad_l, bw - pad_r - zone_total[CIEL_TB_ZONE_RIGHT]);

    int left_end = zone_x[CIEL_TB_ZONE_LEFT] + zone_total[CIEL_TB_ZONE_LEFT];
    int right_start = zone_x[CIEL_TB_ZONE_RIGHT];
    int ideal_center = (bw - zone_total[CIEL_TB_ZONE_CENTER]) / 2;
    if (ideal_center < left_end + 6)
        ideal_center = left_end + 6;
    if (ideal_center + zone_total[CIEL_TB_ZONE_CENTER] > right_start - 6)
        ideal_center = MAX(left_end + 4, right_start - zone_total[CIEL_TB_ZONE_CENTER] - 6);
    zone_x[CIEL_TB_ZONE_CENTER] = ideal_center;

    int cur_x[3] = {zone_x[0], zone_x[1], zone_x[2]};
    int placed[3] = {0, 0, 0};

    for (uint32_t i = 0; i < cfg->count && i < CIEL_TB_MAX_ITEMS; i++) {
        uint8_t k = cfg->items[i].kind;
        uint8_t z = cfg->items[i].zone < 3 ? cfg->items[i].zone : 0;
        int w = (k == CIEL_TB_ITEM_TASKS) ? tasks_w : slot_fixed_width(k);
        if (w <= 0)
            continue;
        if (placed[z] > 0)
            cur_x[z] += ZONE_GAP;
        int vy = (k == CIEL_TB_ITEM_START) ? by + 3 : by + 4;
        int vh = (k == CIEL_TB_ITEM_START) ? bh - 6 : bh - 8;
        rect_t r = rect_make(cur_x[z], vy, w, vh);
        out->slot[i] = r;
        cur_x[z] += w;
        placed[z]++;

        switch (k) {
        case CIEL_TB_ITEM_START:      out->start = r; out->has_start = true; break;
        case CIEL_TB_ITEM_PINNED:     out->pinned = r; out->has_pinned = true; break;
        case CIEL_TB_ITEM_WORKSPACES: out->workspaces = r; out->has_workspaces = true; break;
        case CIEL_TB_ITEM_TASKS:      out->tasks = r; break;
        case CIEL_TB_ITEM_TRAY:       out->tray = r; out->has_tray = true; break;
        case CIEL_TB_ITEM_SHOW_DESK:  out->show_desk = r; out->has_show_desk = true; break;
        default: break;
        }
    }

    if (out->has_tray)
        shell_tray_set_right_edge(out->tray.x + out->tray.w);
    else
        shell_tray_set_right_edge(-1);
}

static size_t task_capacity_for(const tb_computed_t *lay)
{
    size_t total = wm_taskbar_count();
    if (!total || lay->tasks.w <= 0)
        return 0;
    int step = icons_only() ? (TASK_ICON_W + 4) : TASK_MIN_STEP;
    int available = lay->tasks.w;
    if (available >= (int)total * step)
        return total;
    return MAX(1u, (unsigned)MAX(0, available - 2 * TASK_ARROW_W) / (unsigned)step);
}

static rect_t task_button_rect_in(const tb_computed_t *lay, size_t index)
{
    if (!lay->has_tasks || lay->tasks.w <= 0)
        return (rect_t){0};
    int start = lay->tasks.x;
    int avail = lay->tasks.w;
    int width = icons_only() ? TASK_ICON_W : TASK_BUTTON_W;
    size_t total = wm_taskbar_count();
    size_t count = task_capacity_for(lay);
    if (!count)
        return (rect_t){0};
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
    if (width < 16) width = 16;
    return rect_make(start + (int)index * (width + 4), lay->tasks.y, width, lay->tasks.h);
}

static rect_t task_arrow_in(const tb_computed_t *lay, bool right)
{
    int x = right ? lay->tasks.x + lay->tasks.w - TASK_ARROW_W : lay->tasks.x;
    return rect_make(x, lay->tasks.y, TASK_ARROW_W - 2, lay->tasks.h);
}

static rect_t ws_button_rect_in(const tb_computed_t *lay, unsigned index)
{
    if (!lay->has_workspaces)
        return (rect_t){0};
    int x = lay->workspaces.x + (int)index * (WS_BUTTON_W + WS_GAP);
    return rect_make(x, lay->workspaces.y, WS_BUTTON_W, lay->workspaces.h);
}

rect_t shell_start_button_rect(void)
{
    tb_computed_t lay;
    compute_layout(&lay);
    return lay.has_start ? lay.start : rect_make(0, 0, 0, 0);
}

rect_t shell_quick_button_rect(size_t index)
{
    if (!quick_visible() || index >= shell_quick_count())
        return rect_make(0, 0, 0, 0);
    tb_computed_t lay;
    compute_layout(&lay);
    if (!lay.has_pinned)
        return rect_make(0, 0, 0, 0);
    int x = lay.pinned.x + 1 + (int)index * QUICK_ITEM_W;
    return rect_make(x, lay.pinned.y, QUICK_ITEM_W - 2, lay.pinned.h);
}

rect_t shell_task_button_rect(size_t index)
{
    tb_computed_t lay;
    compute_layout(&lay);
    return task_button_rect_in(&lay, index);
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

static void draw_start(rect_t start, const desktop_palette_t *t, bool dark)
{
    bool icon_only = (preferences_taskbar()->flags & CIEL_TB_FLAG_HIDE_START_TEXT) != 0;
    int ix = icon_only ? start.x + (start.w - 16) / 2 : start.x + 6;
    int iy = start.y + (start.h - 16) / 2;
    if (shell_menu_visible()) {
        shell_draw_glossy_pill(start, COLOR_SELECTION, t->frame, t->gloss, t->shadow);
        widget_icon_name(ix, iy, 16, "ciel_white");
    } else if (dark) {
        shell_draw_glossy_pill(start, t->bevel, t->bar_bottom, t->frame, t->title);
        gfx_gradient_v(start.x + 2, start.y + start.h / 2, start.w - 4,
                       start.h - start.h / 2 - 1, t->button, t->bar_bottom);
        widget_icon_name(ix, iy, 16, "ciel_white");
    } else {
        shell_draw_glossy_pill(start, COLOR_PANEL_LIGHT, t->button, COLOR_ACCENT_TEXT, t->title);
        gfx_gradient_v(start.x + 2, start.y + start.h / 2, start.w - 4,
                       start.h - start.h / 2 - 1, t->bevel, t->button);
        widget_icon(ix, iy, 16, ICON_CIEL);
    }
    if (!icon_only)
        gfx_text_bold(start.x + 27, start.y + (start.h - FONT_H) / 2, "Start",
                      shell_menu_visible() ? COLOR_ACCENT_TEXT : COLOR_TEXT_DARK);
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

    tb_computed_t lay;
    compute_layout(&lay);
    rect_t bar = lay.bar;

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

    const ciel_taskbar_layout_t *cfg = preferences_taskbar();
    for (uint32_t s = 0; s < cfg->count && s < CIEL_TB_MAX_ITEMS; s++) {
        rect_t r = lay.slot[s];
        if (r.w <= 0)
            continue;
        switch (cfg->items[s].kind) {
        case CIEL_TB_ITEM_START:
            draw_start(r, t, dark);
            break;
        case CIEL_TB_ITEM_DIVIDER:
            shell_draw_bevel_divider(r.x + r.w / 2 - 1, bar.y + 5, bar.h - 10);
            break;
        case CIEL_TB_ITEM_SPACER:
            break;
        case CIEL_TB_ITEM_SHOW_DESK:
            shell_draw_glossy_pill(r, dark ? t->bar_top : COLOR_PANEL_LIGHT, COLOR_PANEL,
                                   pill_shine, COLOR_BORDER);
            widget_icon_name(r.x + (r.w - 16) / 2, r.y + (r.h - 16) / 2, 16, "desktop");
            break;
        case CIEL_TB_ITEM_PINNED: {
            size_t qcount = shell_quick_count();
            for (size_t i = 0; i < qcount; i++) {
                rect_t q = rect_make(r.x + 1 + (int)i * QUICK_ITEM_W, r.y, QUICK_ITEM_W - 2, r.h);
                const char *id = preferences_pinned_at(i);
                const app_entry_t *app = id ? catalog_find(id) : NULL;
                int ix = q.x + (q.w - 16) / 2;
                int iy = q.y + (q.h - 16) / 2;
                if (app)
                    app_icon_draw(ix, iy, 16, app);
                else
                    widget_icon(ix, iy, 16, ICON_APP);
            }
            break;
        }
        case CIEL_TB_ITEM_WORKSPACES: {
            unsigned cur_ws = wm_workspace_index();
            for (unsigned ws = 0; ws < WM_WORKSPACES; ws++) {
                rect_t wr = ws_button_rect_in(&lay, ws);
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
            break;
        }
        case CIEL_TB_ITEM_TASKS: {
            window_t *focused = wm_focused();
            size_t total = wm_taskbar_count();
            size_t cap = task_capacity_for(&lay);
            size_t overflow = total > cap ? total - cap : 0;
            task_offset = MIN(task_offset, overflow);
            if (overflow) {
                for (int i = 0; i < 2; i++) {
                    rect_t arrow = task_arrow_in(&lay, i != 0);
                    shell_draw_glossy_pill(arrow, dark ? t->bar_top : COLOR_PANEL_LIGHT, COLOR_PANEL,
                                           pill_shine, COLOR_BORDER);
                    bool enabled = i ? task_offset > 0 : task_offset < overflow;
                    widget_text_centered(arrow, i ? ">" : "<",
                                         enabled ? COLOR_TEXT_DARK : COLOR_TEXT_DIM);
                }
            }
            bool compact_mode = icons_only();
            size_t index = 0;
            for (window_t *w = wm_order_first(); w; w = w->order_next) {
                if (!wm_in_taskbar(w))
                    continue;
                rect_t br = task_button_rect_in(&lay, index++);
                if (!br.w)
                    continue;
                bool active = (w == focused) && !w->minimized && wm_on_workspace(w);
                if (active)
                    shell_draw_glossy_pill(br, t->bevel, t->button, active_shine, t->title);
                else
                    shell_draw_glossy_pill(br, dark ? t->bar_top : COLOR_PANEL_LIGHT, COLOR_PANEL,
                                           pill_shine, COLOR_BORDER);
                bool compact = compact_mode || br.w < 62;
                int ix = br.x + (compact ? (br.w - 16) / 2 : 5);
                int iy = br.y + (br.h - 16) / 2;
                if (!w->icon_name || !widget_icon_name(ix, iy, 16, w->icon_name))
                    widget_icon(ix, iy, 16, ICON_APP);
                if (compact) {
                    if (active)
                        gfx_fill_rect(br.x + 5, br.y + br.h - 3, br.w - 10, 2, COLOR_ACCENT);
                    else if (!w->minimized)
                        gfx_fill_rect(br.x + br.w / 2 - 3, br.y + br.h - 3, 6, 2, COLOR_TEXT_DIM);
                    continue;
                }
                gfx_clip_push(rect_make(br.x + 25, br.y, br.w - 30, br.h));
                if (active)
                    gfx_text_bold(br.x + 26, br.y + (br.h - FONT_H) / 2, w->title, COLOR_TEXT_DARK);
                else
                    gfx_text(br.x + 26, br.y + (br.h - FONT_H) / 2, w->title,
                             (w->minimized || !wm_on_workspace(w)) ? COLOR_TEXT_DIM : COLOR_TEXT_DARK);
                gfx_clip_pop();
            }
            break;
        }
        case CIEL_TB_ITEM_TRAY:
            shell_draw_tray();
            break;
        default:
            break;
        }
    }

    gfx_clip_pop();
    shell_damage.taskbar = false;
}

bool shell_handle_taskbar_click(const mouse_event_t *ev)
{
    tb_computed_t lay;
    compute_layout(&lay);

    if (lay.has_tray) {
        for (int i = 0; i < TRAY_COUNT; i++)
            if (rect_contains(shell_tray_item_rect((tray_item_t)i), ev->x, ev->y)) {
                shell_handle_tray_click(ev, (tray_item_t)i);
                return true;
            }
    }

    if (lay.has_tasks) {
        size_t total = wm_taskbar_count();
        size_t capacity = task_capacity_for(&lay);
        if (capacity < total && rect_contains(lay.tasks, ev->x, ev->y)) {
            bool prev = rect_contains(task_arrow_in(&lay, false), ev->x, ev->y);
            bool next = rect_contains(task_arrow_in(&lay, true), ev->x, ev->y);
            if (ev->wheel || ((prev || next) && (ev->pressed & MOUSE_LEFT))) {
                if (ev->wheel ? ev->wheel > 0 : prev)
                    task_offset = MIN(task_offset + capacity, total - capacity);
                else
                    task_offset = task_offset > capacity ? task_offset - capacity : 0;
                shell_damage.taskbar = true;
                return true;
            }
        }
    }

    if (lay.has_workspaces && rect_contains(lay.workspaces, ev->x, ev->y)) {
        if (ev->wheel) {
            unsigned ws = (wm_workspace_index() + (ev->wheel < 0 ? 1u : WM_WORKSPACES - 1u)) % WM_WORKSPACES;
            wm_workspace_switch(ws);
            shell_damage.taskbar = true;
            return true;
        }
        if (ev->pressed & MOUSE_LEFT) {
            for (unsigned ws = 0; ws < WM_WORKSPACES; ws++) {
                if (rect_contains(ws_button_rect_in(&lay, ws), ev->x, ev->y)) {
                    wm_workspace_switch(ws);
                    shell_damage.taskbar = true;
                    return true;
                }
            }
        }
    }

    if (!ev->pressed)
        return true;

    if (lay.has_start && rect_contains(lay.start, ev->x, ev->y)) {
        if (ev->pressed & MOUSE_LEFT)
            shell_menu_toggle();
        return true;
    }

    if (lay.has_show_desk && rect_contains(lay.show_desk, ev->x, ev->y)) {
        if (ev->pressed & MOUSE_LEFT) {
            shell_popup_close();
            wm_show_desktop();
            shell_damage.taskbar = true;
        }
        return true;
    }

    if (lay.has_pinned && rect_contains(lay.pinned, ev->x, ev->y)) {
        size_t qcount = shell_quick_count();
        for (size_t i = 0; i < qcount; i++) {
            rect_t qr = rect_make(lay.pinned.x + 1 + (int)i * QUICK_ITEM_W, lay.pinned.y,
                                  QUICK_ITEM_W - 2, lay.pinned.h);
            if (rect_contains(qr, ev->x, ev->y)) {
                const char *id = preferences_pinned_at(i);
                if (!id)
                    return true;
                if (ev->pressed & MOUSE_LEFT)
                    shell_launch_id(id);
                else if (ev->pressed & MOUSE_RIGHT)
                    shell_open_app_menu(ev->x, lay.bar.y - 1, id);
                return true;
            }
        }
    }

    if (lay.has_tasks) {
        size_t index = 0;
        for (window_t *w = wm_order_first(); w; w = w->order_next) {
            if (!wm_in_taskbar(w))
                continue;
            rect_t r = task_button_rect_in(&lay, index++);
            if (!rect_contains(r, ev->x, ev->y))
                continue;
            if (ev->pressed & MOUSE_RIGHT) {
                shell_open_window_menu(ev->x, lay.bar.y - 1, w);
            } else if (ev->pressed & MOUSE_MIDDLE) {
                wm_request_close(w);
            } else if (ev->pressed & MOUSE_LEFT) {
                if (!wm_on_workspace(w)) {
                    wm_workspace_switch(w->workspace);
                    wm_focus(w);
                } else if (w == wm_focused() && !w->minimized) {
                    wm_toggle_minimize(w);
                } else {
                    wm_focus(w);
                }
            }
            shell_damage.taskbar = true;
            return true;
        }
    }

    if (ev->pressed & MOUSE_RIGHT)
        shell_open_tray_menu(ev->x, lay.bar.y - 1);
    return true;
}

const char *shell_quick_label(size_t index)
{
    const char *id = preferences_pinned_at(index);
    const app_entry_t *app = id ? catalog_find(id) : NULL;
    return app ? app->name : (id ? id : "");
}
