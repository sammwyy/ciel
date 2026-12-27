#include "internal.h"

#define START_BUTTON_W  78

#define QUICK_ITEM_W    24
#define TASK_START_X    (START_BUTTON_W + 18 + QUICK_COUNT * QUICK_ITEM_W + 10)
#define TASK_BUTTON_W   148

typedef struct {
    const char *role;
    const char *icon;
    const char *label;
} quick_item_t;

static const quick_item_t quick_items[QUICK_COUNT] = {
    { "file_manager", "folder",   "Files" },
    { "terminal",     "terminal", "Terminal" },
    { "media_player", "music",    "Music Player" },
};

/* Taskbar */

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
    rect_t bar = shell_taskbar_rect();
    int x = START_BUTTON_W + 18 + (int)index * QUICK_ITEM_W;
    return rect_make(x, bar.y + 4, QUICK_ITEM_W - 2, TASKBAR_HEIGHT - 8);
}

rect_t shell_task_button_rect(size_t index)
{
    rect_t bar   = shell_taskbar_rect();
    int    start = TASK_START_X;
    int    width = TASK_BUTTON_W;
    int    avail = bar.w - start - shell_tray_width() - 8;
    size_t count = wm_count();
    if (count && (int)(count * (size_t)(width + 4)) > avail)
        width = MAX(70, avail / (int)count - 4);
    return rect_make(start + (int)index * (width + 4), bar.y + 4, width,
                     TASKBAR_HEIGHT - 8);
}

static bool task_button_visible(rect_t r)
{
    return r.x + r.w <= gfx_width() - shell_tray_width() - 4;
}

/* Rounded 2px early-2000s glossy pill button. */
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
}

void shell_draw_bevel_divider(int x, int y, int h)
{
    gfx_vline(x, y, h, RGB(0x6e, 0x86, 0xaa));
    gfx_vline(x + 1, y, h, RGB(0xe8, 0xf0, 0xfc));
}

static void draw_grip_dots(int x, int y)
{
    for (int row = 0; row < 4; row++) {
        for (int col = 0; col < 2; col++) {
            int dx = x + col * 4;
            int dy = y + row * 4;
            gfx_pixel(dx, dy, RGB(0x5b, 0x72, 0x98));
            gfx_pixel(dx + 1, dy + 1, RGB(0xf2, 0xf7, 0xff));
        }
    }
}

void shell_draw_taskbar(void)
{
    rect_t bar = shell_taskbar_rect();

    gfx_clip_reset();
    gfx_clip_push(bar);

    /* Early-2000s glossy ice-silver taskbar gradient matching ref.png */
    int mid = bar.h / 2;
    gfx_gradient_v(bar.x, bar.y + 2, bar.w, mid - 2,
                   RGB(0xd8, 0xe4, 0xf4), RGB(0xbc, 0xcf, 0xea));
    gfx_gradient_v(bar.x, bar.y + mid, bar.w, bar.h - mid - 1,
                   RGB(0xb3, 0xc7, 0xe6), RGB(0x9c, 0xb4, 0xd8));
    gfx_hline(bar.x, bar.y, bar.w, COLOR_TASKBAR_EDGE);
    gfx_hline(bar.x, bar.y + 1, bar.w, RGB(0xf0, 0xf6, 0xff));
    gfx_hline(bar.x, bar.y + bar.h - 1, bar.w, RGB(0x73, 0x8f, 0xba));

    /* Glossy sky-blue Start button with Ciel swallow emblem */
    rect_t start = shell_start_button_rect();
    if (shell_menu_visible()) {
        shell_draw_glossy_pill(start, RGB(0x46, 0x72, 0xc0), RGB(0x27, 0x4b, 0x8e),
                         RGB(0x7a, 0xa2, 0xe0), RGB(0x1f, 0x3b, 0x72));
        widget_icon_name(start.x + 6, start.y + (start.h - 16) / 2, 16,
                         "ciel_white");
    } else {
        shell_draw_glossy_pill(start, RGB(0xf0, 0xf7, 0xff), RGB(0x88, 0xb2, 0xea),
                         RGB(0xff, 0xff, 0xff), RGB(0x46, 0x70, 0xb0));
        gfx_gradient_v(start.x + 2, start.y + start.h / 2, start.w - 4,
                       start.h - start.h / 2 - 1,
                       RGB(0xa6, 0xc8, 0xf2), RGB(0x86, 0xb0, 0xe8));
        widget_icon(start.x + 6, start.y + (start.h - 16) / 2, 16, ICON_CIEL);
    }
    gfx_text(start.x + 27, start.y + (start.h - FONT_H) / 2, "Start",
             shell_menu_visible() ? RGB(0xff, 0xff, 0xff) : RGB(0x0c, 0x22, 0x52));

    /* Early-2000s grip dots + Quick Launch icons + divider */
    draw_grip_dots(start.x + start.w + 5, bar.y + 7);
    for (size_t i = 0; i < QUICK_COUNT; i++) {
        rect_t q = shell_quick_button_rect(i);
        widget_icon_name(q.x + (q.w - 16) / 2, q.y + (q.h - 16) / 2, 16,
                         quick_items[i].icon);
    }
    shell_draw_bevel_divider(TASK_START_X - 6, bar.y + 5, bar.h - 10);

    /* One rounded glossy button per window, highlighting the focused one. */
    window_t *focused = wm_focused();
    size_t    index   = 0;
    for (window_t *w = wm_bottom(); w; w = w->above, index++) {
        rect_t r = shell_task_button_rect(index);
        if (!task_button_visible(r))
            break;
        bool active = (w == focused) && !w->minimized;
        if (active) {
            shell_draw_glossy_pill(r, RGB(0xc4, 0xd8, 0xf5), RGB(0x98, 0xba, 0xe8),
                             RGB(0xeb, 0xf4, 0xff), RGB(0x4d, 0x75, 0xb2));
        } else {
            shell_draw_glossy_pill(r, RGB(0xf0, 0xf4, 0xfa), RGB(0xc9, 0xd6, 0xe8),
                             RGB(0xff, 0xff, 0xff), RGB(0x82, 0x97, 0xb5));
        }
        if (!w->icon_name ||
            !widget_icon_name(r.x + 5, r.y + (r.h - 16) / 2, 16, w->icon_name))
            widget_icon(r.x + 5, r.y + (r.h - 16) / 2, 16, ICON_APP);

        gfx_clip_push(rect_make(r.x + 25, r.y, r.w - 30, r.h));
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
    if (!ev->pressed)
        return true;

    if (rect_contains(shell_start_button_rect(), ev->x, ev->y)) {
        if (ev->pressed & MOUSE_LEFT)
            shell_menu_toggle();
        return true;
    }

    for (size_t i = 0; i < QUICK_COUNT; i++) {
        if (rect_contains(shell_quick_button_rect(i), ev->x, ev->y)) {
            if (ev->pressed & MOUSE_LEFT)
                shell_launch_role(quick_items[i].role);
            return true;
        }
    }

    size_t index = 0;
    for (window_t *w = wm_bottom(); w; w = w->above, index++) {
        rect_t r = shell_task_button_rect(index);
        if (!task_button_visible(r) || !rect_contains(r, ev->x, ev->y))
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
        shell_open_desktop_menu(ev->x, shell_taskbar_rect().y - 1);
    return true;
}

const char *shell_quick_label(size_t index)
{
    return quick_items[index].label;
}
