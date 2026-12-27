#include "internal.h"
#include <ciel/audio/audio.h>
#include <ciel/lib/printf.h>
#include <ciel/preferences.h>

#define POPUP_MAX_ITEMS 12
#define POPUP_ITEM_H    22

typedef enum {
    ACT_NONE,
    ACT_OPEN_ITEM,
    ACT_DESKTOP_FOLDER,
    ACT_LAUNCH,        /* arg: application ID */
    ACT_SETTINGS,      /* arg: section name */
    ACT_ROLE,
    ACT_SHOW_DESKTOP,
    ACT_WIN_RESTORE,
    ACT_WIN_MINIMIZE,
    ACT_WIN_MAXIMIZE,
    ACT_WIN_CLOSE,
    ACT_TOGGLE_MUTE,
    ACT_RESTART,
    ACT_SHUTDOWN,
} action_t;

typedef struct {
    const char *label; /* NULL draws a separator */
    const char *icon;
    action_t    action;
    const char *arg;
} popup_item_t;

/* Context menu or calendar, drawn above everything but the cursor. */
static popup_kind_t popup_kind;
static popup_item_t popup_items[POPUP_MAX_ITEMS];
static size_t       popup_count;
static int          popup_hot = -1;
static rect_t       popup_rect;
static window_t    *popup_window;

/* Popups: context menus and the calendar */

void shell_popup_close(void)
{
    if (popup_kind == POPUP_NONE)
        return;
    bool calendar = popup_kind == POPUP_CALENDAR;
    popup_kind = POPUP_NONE;
    popup_window = NULL;
    popup_hot = -1;
    wm_expose_rect(popup_rect);
    if (calendar)
        shell_damage.taskbar = true;
}

static void popup_add(const char *label, const char *icon, action_t action,
                      const char *arg)
{
    if (popup_count < POPUP_MAX_ITEMS)
        popup_items[popup_count++] = (popup_item_t){ label, icon, action, arg };
}

static int popup_item_height(size_t i)
{
    return popup_items[i].label ? POPUP_ITEM_H : 9;
}

/* Lay the collected items out at (x, y), flipping upwards/leftwards so the
 * menu never leaves the screen or covers the taskbar. */
static void popup_show_menu(int x, int y)
{
    int width = 150, height = 8;
    for (size_t i = 0; i < popup_count; i++) {
        if (popup_items[i].label)
            width = MAX(width, gfx_text_width(popup_items[i].label) + 48);
        height += popup_item_height(i);
    }
    rect_t space = wm_workspace();
    if (x + width > gfx_width())
        x = MAX(0, x - width);
    if (y + height > space.h)
        y = MAX(0, y - height);
    popup_rect = rect_make(x, y, width, height);
    popup_kind = POPUP_MENU;
    popup_hot = -1;
    shell_damage.popup = true;
}

static rect_t popup_item_rect(size_t index)
{
    int y = popup_rect.y + 4;
    for (size_t i = 0; i < index; i++)
        y += popup_item_height(i);
    return rect_make(popup_rect.x + 3, y, popup_rect.w - 6,
                     popup_item_height(index));
}

void shell_open_desktop_menu(int x, int y)
{
    shell_popup_close();
    popup_count = 0;
    popup_add("Terminal", "terminal", ACT_ROLE, "terminal");
    popup_add("Open Desktop folder", "folder", ACT_DESKTOP_FOLDER, NULL);
    popup_add(NULL, NULL, ACT_NONE, NULL);
    popup_add("Display settings", "display", ACT_SETTINGS, "display");
    popup_add("Appearance", "wallpaper", ACT_SETTINGS, "appearance");
    popup_add(NULL, NULL, ACT_NONE, NULL);
    popup_add("Task Manager", "taskmgr", ACT_LAUNCH, APP_TASKMGR);
    popup_add("Settings", "settings", ACT_LAUNCH, APP_SETTINGS);
    popup_add(NULL, NULL, ACT_NONE, NULL);
    popup_add("Show desktop", "desktop", ACT_SHOW_DESKTOP, NULL);
    popup_add("About Ciel", "info", ACT_LAUNCH, APP_ABOUT);
    popup_show_menu(x, y);
}

void shell_open_icon_menu(int x, int y, const char *icon)
{
    shell_popup_close();
    popup_count = 0;
    popup_add("Open", icon, ACT_OPEN_ITEM, NULL);
    popup_add("Open Desktop folder", "folder", ACT_DESKTOP_FOLDER, NULL);
    popup_show_menu(x, y);
}

void shell_open_window_menu(int x, int y, window_t *win)
{
    shell_popup_close();
    popup_count = 0;
    if (win->minimized)
        popup_add("Restore", "up", ACT_WIN_RESTORE, NULL);
    else
        popup_add("Minimize", "down", ACT_WIN_MINIMIZE, NULL);
    popup_add(win->maximized ? "Restore size" : "Maximize", "desktop",
              ACT_WIN_MAXIMIZE, NULL);
    popup_add(NULL, NULL, ACT_NONE, NULL);
    popup_add("Close", "close", ACT_WIN_CLOSE, NULL);
    popup_show_menu(x, y);
    popup_window = win;
}

void shell_open_tray_menu(int x, int y)
{
    shell_popup_close();
    popup_count = 0;
    popup_add(audio_is_muted() ? "Unmute sound" : "Mute sound",
              audio_is_muted() ? "volume" : "volume_mute", ACT_TOGGLE_MUTE,
              NULL);
    popup_add("Sound settings", "volume", ACT_SETTINGS, "sounds");
    popup_add("Network settings", "network", ACT_SETTINGS, "network");
    popup_add("Settings", "settings", ACT_LAUNCH, APP_SETTINGS);
    popup_add("Task Manager", "taskmgr", ACT_LAUNCH, APP_TASKMGR);
    popup_show_menu(x, y);
}

void shell_open_calendar(void)
{
    bool was_open = popup_kind == POPUP_CALENDAR;
    shell_popup_close();
    if (was_open)
        return;
    rect_t clock = shell_tray_item_rect(TRAY_CLOCK);
    int w = 7 * 28 + 24, h = 7 * 20 + 70;
    popup_rect = rect_make(MIN(clock.x + clock.w, gfx_width() - 4) - w,
                           gfx_height() - TASKBAR_HEIGHT - h - 2, w, h);
    popup_kind = POPUP_CALENDAR;
    shell_damage.popup = true;
    shell_damage.taskbar = true;
}

static bool window_alive(window_t *target)
{
    for (window_t *w = wm_bottom(); w; w = w->above)
        if (w == target)
            return true;
    return false;
}

static void run_action(action_t action, const char *arg, window_t *win)
{
    switch (action) {
    case ACT_OPEN_ITEM:
        shell_open_selected();
        break;
    case ACT_DESKTOP_FOLDER:
        shell_open_path(known_path(CIEL_PATH_DESKTOP));
        break;
    case ACT_LAUNCH:
        shell_launch_id(arg);
        break;
    case ACT_SETTINGS:
        shell_launch_settings(arg);
        break;
    case ACT_ROLE:
        shell_launch_role(arg);
        break;
    case ACT_SHOW_DESKTOP:
        wm_show_desktop();
        break;
    case ACT_WIN_RESTORE:
        if (win)
            wm_focus(win);
        break;
    case ACT_WIN_MINIMIZE:
        if (win && !win->minimized)
            wm_toggle_minimize(win);
        break;
    case ACT_WIN_MAXIMIZE:
        if (win) {
            wm_focus(win);
            wm_toggle_maximize(win);
        }
        break;
    case ACT_WIN_CLOSE:
        if (win)
            wm_request_close(win);
        break;
    case ACT_TOGGLE_MUTE:
        audio_set_muted(!audio_is_muted());
        preferences_audio_changed();
        break;
    case ACT_RESTART:
        desktop_shutdown(true);
        break;
    case ACT_SHUTDOWN:
        desktop_shutdown(false);
        break;
    case ACT_NONE:
        break;
    }
    shell_damage.taskbar = true;
}

static void popup_activate(int index)
{
    if (popup_kind != POPUP_MENU || index < 0 || index >= (int)popup_count ||
        !popup_items[index].label)
        return;
    popup_item_t item = popup_items[index];
    window_t *win = popup_window && window_alive(popup_window) ? popup_window
                                                               : NULL;
    shell_popup_close();
    run_action(item.action, item.arg, win);
}

static void popup_move(int delta)
{
    if (!popup_count)
        return;
    int index = popup_hot;
    for (size_t guard = 0; guard < popup_count; guard++) {
        index = (index + delta + (int)popup_count) % (int)popup_count;
        if (popup_items[index].label)
            break;
    }
    popup_hot = index;
    shell_damage.popup = true;
}

void shell_draw_popup(void)
{
    if (popup_kind == POPUP_NONE)
        return;
    rect_t r = popup_rect;
    gfx_clip_reset();
    gfx_clip_push(r);
    if (popup_kind == POPUP_CALENDAR) {
        shell_draw_calendar(r);
    } else {
        widget_panel(r, COLOR_PANEL_LIGHT, desktop_colors->frame);
        for (size_t i = 0; i < popup_count; i++) {
            rect_t item = popup_item_rect(i);
            if (!popup_items[i].label) {
                gfx_hline(item.x + 4, item.y + 4, item.w - 8,
                          desktop_colors->inactive);
                continue;
            }
            bool hot = (int)i == popup_hot;
            if (hot) {
                gfx_gradient_v(item.x, item.y, item.w, item.h,
                               COLOR_SELECTION, COLOR_ACCENT_DARK);
                gfx_rect(item.x, item.y, item.w, item.h, desktop_colors->frame);
            }
            if (popup_items[i].icon)
                widget_icon_name(item.x + 6, item.y + (item.h - 16) / 2, 16,
                                 popup_items[i].icon);
            gfx_text(item.x + 30, item.y + (item.h - FONT_H) / 2,
                     popup_items[i].label,
                     hot ? COLOR_ACCENT_TEXT : COLOR_TEXT);
        }
    }
    gfx_clip_pop();
    shell_damage.popup = false;
}

/* Returns true when an open popup consumed the event. */
bool shell_handle_popup_mouse(const mouse_event_t *ev)
{
    if (popup_kind == POPUP_NONE)
        return false;
    if (rect_contains(popup_rect, ev->x, ev->y)) {
        if (popup_kind == POPUP_MENU) {
            int hot = -1;
            for (size_t i = 0; i < popup_count; i++)
                if (popup_items[i].label &&
                    rect_contains(popup_item_rect(i), ev->x, ev->y))
                    hot = (int)i;
            if (hot != popup_hot) {
                popup_hot = hot;
                shell_damage.popup = true;
            }
            if (ev->released & (MOUSE_LEFT | MOUSE_RIGHT) && hot >= 0)
                popup_activate(hot);
        }
        return true;
    }
    if (ev->pressed) {
        /* A click elsewhere dismisses the popup; a click on the clock
         * must not immediately reopen the calendar it just closed. */
        bool on_clock = popup_kind == POPUP_CALENDAR &&
                        rect_contains(shell_tray_item_rect(TRAY_CLOCK), ev->x, ev->y);
        shell_popup_close();
        return on_clock;
    }
    return false;
}

bool shell_popup_key(const key_event_t *ev)
{
    if (popup_kind == POPUP_MENU) {
        switch (ev->code) {
        case KEY_ESCAPE:
            shell_popup_close();
            return true;
        case KEY_UP:
            popup_move(-1);
            return true;
        case KEY_DOWN:
            popup_move(1);
            return true;
        case KEY_ENTER:
            popup_activate(popup_hot);
            return true;
        default:
            break;
        }
    } else if (popup_kind == POPUP_CALENDAR && ev->code == KEY_ESCAPE) {
        shell_popup_close();
        return true;
    }
    return false;
}

popup_kind_t shell_popup_current(void)
{
    return popup_kind;
}

bool shell_popup_overlaps(rect_t area)
{
    return popup_kind != POPUP_NONE && !rect_empty(rect_intersect(popup_rect, area));
}
