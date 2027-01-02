#include "internal.h"
#include <ciel/fs/path.h>
#include <ciel/lib/printf.h>
#include <ciel/preferences.h>
#include <ciel/proc/process.h>
#include <ciel/user_window.h>
#include <uapi/ciel/file_menu.h>

#define POPUP_MAX_ITEMS 20
#define POPUP_ITEM_H    22

typedef enum {
    ACT_NONE,
    ACT_FILE,
    ACT_DESKTOP_FOLDER,
    ACT_LAUNCH,        /* arg: application ID */
    ACT_SETTINGS,      /* arg: section name */
    ACT_ROLE,
    ACT_SHOW_DESKTOP,
    ACT_WIN_RESTORE,
    ACT_WIN_MINIMIZE,
    ACT_WIN_MAXIMIZE,
    ACT_WIN_SNAP_LEFT,
    ACT_WIN_SNAP_RIGHT,
    ACT_WIN_NEXT_WS,
    ACT_WIN_CLOSE,
    ACT_TASKBAR_ICONS_ONLY,
    ACT_TASKBAR_AUTOHIDE,
    ACT_APP_OPEN,
    ACT_APP_PIN,
    ACT_APP_SHORTCUT,
    ACT_APP_LOCATION,
    ACT_APP_PROPERTIES,
    ACT_APP_UNINSTALL,
    ACT_INDICATOR,
    ACT_MOVE_ICON,
    ACT_TRAY_COMMAND,
    ACT_CLIP_PICK,
    ACT_LOCK,
    ACT_NOTIFICATIONS,
    ACT_SCREENSHOT,
    ACT_GUIDE,
    ACT_RESTART,
    ACT_SHUTDOWN,
} action_t;

typedef struct {
    const char *label; /* NULL draws a separator */
    const char *icon;
    action_t    action;
    const char *arg;
    tray_item_t indicator;
    unsigned verb;
} popup_item_t;

/* Context menu or calendar, drawn above everything but the cursor. */
static popup_kind_t popup_kind;
static popup_item_t popup_items[POPUP_MAX_ITEMS];
static size_t       popup_count;
static int          popup_hot = -1;
static rect_t       popup_rect;
static window_t    *popup_window;
static char file_name[FS_NAME_MAX];
static char context_app_id[CIEL_NAME_MAX];
static char clip_labels[8][48];
static tray_item_t indicator = TRAY_COUNT;

/* App Properties modal overlay */
static bool props_open;
static char props_app_id[CIEL_NAME_MAX];
static rect_t props_rect, props_open_btn, props_close_btn;

/* Popups: context menus and the calendar */

void shell_popup_close(void)
{
    if (popup_kind == POPUP_NONE)
        return;
    bool tray = popup_kind == POPUP_TRAY;
    popup_kind = POPUP_NONE;
    shell_damage.popup = false;
    popup_window = NULL;
    popup_hot = -1;
    wm_expose_rect(popup_rect);
    if (tray) {
        indicator = TRAY_COUNT;
        shell_indicator_reset();
        shell_damage.taskbar = true;
    }
}

static void popup_add(const char *label, const char *icon, action_t action,
                      const char *arg)
{
    if (popup_count < POPUP_MAX_ITEMS)
        popup_items[popup_count++] = (popup_item_t){ label, icon, action, arg, TRAY_COUNT, 0 };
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
    file_name[0] = 0;
    popup_add("New file", "new", ACT_FILE, NULL);
    popup_items[0].verb = CIEL_FM_NEW_FILE;
    popup_add("New folder", "new_folder", ACT_FILE, NULL);
    popup_items[1].verb = CIEL_FM_NEW_DIR;
    popup_add(NULL, NULL, ACT_NONE, NULL);
    popup_add("Terminal", "terminal", ACT_ROLE, "terminal");
    popup_add("Open Desktop folder", "folder", ACT_DESKTOP_FOLDER, NULL);
    popup_add("Keyboard shortcuts", "info", ACT_GUIDE, NULL);
    popup_add(NULL, NULL, ACT_NONE, NULL);
    popup_add("Display settings", "display", ACT_SETTINGS, "display");
    popup_add("Settings", "settings", ACT_LAUNCH, APP_SETTINGS);
    popup_show_menu(x, y);
}

void shell_open_icon_menu(int x, int y, const char *name, bool file)
{
    shell_popup_close();
    popup_count = 0;
    strlcpy(file_name, name, sizeof(file_name));
    ciel_file_command_t items[CIEL_FILE_MENU_MAX];
    unsigned n = ciel_file_menu(items, file, path_has_suffix(name, ".elf"), false, true);
    for (unsigned i = 0; i < n; i++) {
        popup_add(items[i].label, items[i].icon, ACT_FILE, NULL);
        popup_items[i].verb = items[i].action;
    }
    popup_show_menu(x, y);
}

void shell_open_window_menu(int x, int y, window_t *win)
{
    shell_popup_close();
    popup_count = 0;
    if (win->type == CIEL_WIN_NORMAL) {
        if (win->minimized)
            popup_add("Restore", "up", ACT_WIN_RESTORE, NULL);
        else
            popup_add("Minimize", "down", ACT_WIN_MINIMIZE, NULL);
        popup_add(win->maximized ? "Restore size" : "Maximize", "desktop",
                  ACT_WIN_MAXIMIZE, NULL);
        popup_add("Snap left", "back", ACT_WIN_SNAP_LEFT, NULL);
        popup_add("Snap right", "forward", ACT_WIN_SNAP_RIGHT, NULL);
        popup_add("Move to next workspace", "forward", ACT_WIN_NEXT_WS, NULL);
        popup_add(NULL, NULL, ACT_NONE, NULL);
    }
    const char *app_id = process_app_id(desktop_user_window_pid(win));
    if (app_id && *app_id && catalog_find(app_id)) {
        strlcpy(context_app_id, app_id, sizeof(context_app_id));
        popup_add(preferences_is_pinned(app_id) ? "Unpin from taskbar" : "Pin to taskbar",
                  "desktop", ACT_APP_PIN, NULL);
        popup_add(NULL, NULL, ACT_NONE, NULL);
    }
    popup_add("Close", "close", ACT_WIN_CLOSE, NULL);
    popup_show_menu(x, y);
    popup_window = win;
}

void shell_open_app_menu(int x, int y, const char *app_id)
{
    if (!app_id || !*app_id)
        return;
    const app_entry_t *app = catalog_find(app_id);
    if (!app)
        return;
    shell_popup_close();
    popup_count = 0;
    strlcpy(context_app_id, app_id, sizeof(context_app_id));
    popup_add("Open", app->icon_name ? app->icon_name : "app", ACT_APP_OPEN, NULL);
    popup_add(preferences_is_pinned(app_id) ? "Unpin from taskbar" : "Pin to taskbar",
              "desktop", ACT_APP_PIN, NULL);
    popup_add("Create desktop shortcut", "new", ACT_APP_SHORTCUT, NULL);
    popup_add("Open location", "folder", ACT_APP_LOCATION, NULL);
    popup_add(NULL, NULL, ACT_NONE, NULL);
    popup_add("Properties", "info", ACT_APP_PROPERTIES, NULL);
    popup_add("Uninstall", "delete", ACT_APP_UNINSTALL, NULL);
    popup_show_menu(x, y);
}

void shell_open_tray_menu(int x, int y)
{
    shell_popup_close();
    popup_count = 0;
    static const tray_item_t items[] = {
        TRAY_NETWORK, TRAY_VOLUME, TRAY_LAYOUT, TRAY_MEMORY, TRAY_DRIVES, TRAY_CLOCK, TRAY_APP, TRAY_BATTERY
    };
    for (unsigned i = 0; i < ARRAY_SIZE(items); i++) {
        if (items[i] == TRAY_BATTERY && !shell_tray_exists(items[i]))
            continue;
        popup_add(items[i] == TRAY_APP ? "Application icons" : shell_tray_label(items[i]),
                  NULL, ACT_INDICATOR, NULL);
        popup_items[popup_count-1].indicator = items[i];
    }
    popup_add(NULL, NULL, ACT_NONE, NULL);
    popup_add("Icons only", NULL, ACT_TASKBAR_ICONS_ONLY, NULL);
    popup_add("Auto-hide taskbar", NULL, ACT_TASKBAR_AUTOHIDE, NULL);
    popup_add("Taskbar settings...", "settings", ACT_SETTINGS, "taskbar");
    popup_add("Notifications", "info", ACT_NOTIFICATIONS, NULL);
    popup_add("Take screenshot", "image", ACT_SCREENSHOT, NULL);
    popup_add("Lock screen", "user", ACT_LOCK, NULL);
    popup_add("Task Manager", "taskmgr", ACT_LAUNCH, APP_TASKMGR);
    popup_add("Show desktop", "desktop", ACT_SHOW_DESKTOP, NULL);
    popup_show_menu(x, y);
}

void shell_open_clipboard_menu(void)
{
    size_t n = clipboard_history_count();
    if (!n) {
        desktop_notify("Clipboard history is empty");
        return;
    }
    shell_popup_close();
    popup_count = 0;
    for (size_t i = 0; i < n && i < 8; i++) {
        size_t len = 0;
        const char *text = clipboard_history_at(i, &len);
        size_t o = 0;
        for (size_t k = 0; k < len && o < sizeof(clip_labels[i]) - 4; k++) {
            unsigned char ch = (unsigned char)text[k];
            clip_labels[i][o++] = ch < 32 ? ' ' : (char)ch;
        }
        if (len > o) {
            clip_labels[i][o++] = '.';
            clip_labels[i][o++] = '.';
            clip_labels[i][o++] = '.';
        }
        clip_labels[i][o] = '\0';
        popup_add(clip_labels[i], "text", ACT_CLIP_PICK, NULL);
        popup_items[popup_count - 1].verb = (unsigned)i;
    }
    rect_t space = wm_workspace();
    popup_show_menu(space.w / 2 - 110, space.h / 2 - (int)popup_count * POPUP_ITEM_H / 2);
}

void shell_open_indicator_menu(tray_item_t item, int x, int y)
{
    bool hidden = !shell_tray_item_rect(item).w;
    shell_popup_close();
    popup_count = 0;
    popup_add(hidden ? "Show on taskbar" : "Move to hidden icons", hidden ? "down" : "up",
              ACT_MOVE_ICON, NULL);
    popup_items[0].indicator = item;
    const char *command = shell_tray_command(item);
    if (command && *command) {
        popup_add(command, NULL, ACT_TRAY_COMMAND, NULL);
        popup_items[1].indicator = item;
    }
    popup_add(NULL, NULL, ACT_NONE, NULL);
    popup_add("Taskbar settings...", "settings", ACT_SETTINGS, "taskbar");
    popup_show_menu(x, y);
}

tray_item_t shell_tray_active(void) { return indicator; }

void shell_open_indicator(tray_item_t item, rect_t anchor)
{
    shell_popup_close();
    indicator = item;
    popup_rect = shell_indicator_size(item);
    popup_rect.x = CLAMP(anchor.x + anchor.w - popup_rect.w/2 - 12,
                         4, gfx_width() - popup_rect.w - 4);
    popup_rect.y = shell_taskbar_rect().y - popup_rect.h - 2;
    popup_kind = POPUP_TRAY;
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

static void create_app_shortcut(const app_entry_t *app)
{
    if (!app || !app->name || !app->bundle)
        return;
    fs_node_t *desktop = NULL;
    const char *desk_path = known_path(CIEL_PATH_DESKTOP);
    if (fs_resolve(fs_root(), desk_path, &desktop) &&
        fs_mkdir_p(fs_root(), desk_path, &desktop)) {
        desktop_notify("Could not access Desktop folder");
        return;
    }
    fs_result_t r = fs_symlink(desktop, app->name, app->bundle);
    if (r == FS_ERR_EXIST) {
        desktop_notify("Desktop shortcut for %s already exists", app->name);
    } else if (r) {
        desktop_notify("Could not create shortcut: %s", fs_strerror(r));
    } else {
        shell_build_desktop_icons();
        wm_invalidate_all();
        desktop_notify("Created desktop shortcut for %s", app->name);
    }
}

static void open_app_props(const char *app_id)
{
    if (!app_id || !*app_id || !catalog_find(app_id))
        return;
    strlcpy(props_app_id, app_id, sizeof(props_app_id));
    rect_t space = wm_workspace();
    int w = MIN(420, space.w - 24);
    int h = MIN(252, space.h - 24);
    props_rect = rect_make(space.x + (space.w - w) / 2,
                           space.y + (space.h - h) / 2, w, h);
    props_close_btn = rect_make(props_rect.x + w - 92, props_rect.y + h - 38, 78, 26);
    props_open_btn = rect_make(props_close_btn.x - 86, props_close_btn.y, 78, 26);
    props_open = true;
    wm_expose_rect(rect_make(props_rect.x - 8, props_rect.y - 8,
                             props_rect.w + 16, props_rect.h + 16));
}

static void close_app_props(void)
{
    if (!props_open)
        return;
    props_open = false;
    wm_expose_rect(rect_make(props_rect.x - 8, props_rect.y - 8,
                             props_rect.w + 16, props_rect.h + 16));
}

static void uninstall_app(const app_entry_t *app)
{
    if (!app)
        return;
    if (!app->personal) {
        desktop_notify("%s is a built-in system app", app->name);
        return;
    }
    char name[CIEL_NAME_MAX], id[CIEL_NAME_MAX], bundle[FS_PATH_MAX];
    strlcpy(name, app->name, sizeof(name));
    strlcpy(id, app->id, sizeof(id));
    strlcpy(bundle, app->bundle, sizeof(bundle));

    fs_result_t r = fs_remove(fs_root(), bundle, true);
    if (r) {
        desktop_notify("Could not uninstall %s: %s", name, fs_strerror(r));
        return;
    }
    fs_node_t *desktop = NULL;
    if (!fs_resolve(fs_root(), known_path(CIEL_PATH_DESKTOP), &desktop))
        fs_remove(desktop, name, false);
    preferences_unpin(id);
    catalog_refresh();
    shell_build_menu();
    shell_build_desktop_icons();
    wm_invalidate_all();
    desktop_notify("Uninstalled %s", name);
}

static void run_action(popup_item_t item, window_t *win)
{
    const char *arg = item.arg;
    switch (item.action) {
    case ACT_FILE:
        if (item.verb == CIEL_FM_OPEN)
            shell_open_selected();
        else
            shell_file_action(item.verb, file_name);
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
    case ACT_WIN_SNAP_LEFT:
        if (win) {
            wm_focus(win);
            wm_snap(win, -1);
        }
        break;
    case ACT_WIN_SNAP_RIGHT:
        if (win) {
            wm_focus(win);
            wm_snap(win, 1);
        }
        break;
    case ACT_WIN_NEXT_WS:
        if (win) {
            unsigned next = (win->workspace + 1u) % WM_WORKSPACES;
            wm_window_move_workspace(win, next);
            desktop_notify("Moved to workspace %u", next + 1u);
        }
        break;
    case ACT_WIN_CLOSE:
        if (win)
            wm_request_close(win);
        break;
    case ACT_TASKBAR_ICONS_ONLY:
        preferences_set_ux(preferences_ux() ^ CIEL_UX_TASKBAR_ICONS_ONLY);
        break;
    case ACT_TASKBAR_AUTOHIDE:
        preferences_set_ux(preferences_ux() ^ CIEL_UX_TASKBAR_AUTOHIDE);
        shell_taskbar_sync_autohide();
        break;
    case ACT_APP_OPEN:
        shell_launch_id(context_app_id);
        break;
    case ACT_APP_PIN: {
        const app_entry_t *app = catalog_find(context_app_id);
        bool pinned = preferences_pin_toggle(context_app_id);
        if (app)
            desktop_notify(pinned ? "Pinned %s to taskbar" : "Unpinned %s from taskbar",
                           app->name);
        break;
    }
    case ACT_APP_SHORTCUT:
        create_app_shortcut(catalog_find(context_app_id));
        break;
    case ACT_APP_LOCATION: {
        const app_entry_t *app = catalog_find(context_app_id);
        if (app && app->bundle)
            shell_open_path(app->bundle);
        break;
    }
    case ACT_APP_PROPERTIES:
        open_app_props(context_app_id);
        break;
    case ACT_APP_UNINSTALL:
        uninstall_app(catalog_find(context_app_id));
        break;
    case ACT_INDICATOR:
        preferences_set_shell(preferences_shell() ^ shell_tray_mask(item.indicator));
        break;
    case ACT_MOVE_ICON:
        shell_tray_move(item.indicator);
        break;
    case ACT_TRAY_COMMAND: {
        rect_t anchor = shell_tray_item_rect(item.indicator);
        shell_tray_activate(item.indicator, anchor.w ? anchor : shell_tray_item_rect(TRAY_MORE), MOUSE_RIGHT);
        break;
    }
    case ACT_CLIP_PICK:
        if (clipboard_history_select(item.verb))
            desktop_notify("Copied item to clipboard");
        break;
    case ACT_LOCK:
        shell_lock_screen();
        break;
    case ACT_NOTIFICATIONS:
        shell_notify_history_toggle();
        break;
    case ACT_SCREENSHOT:
        shell_screenshot(false);
        break;
    case ACT_GUIDE:
        shell_guide_toggle();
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
    run_action(item, win);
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
    if (popup_kind == POPUP_TRAY) {
        shell_draw_indicator(indicator, r);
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
            bool checked =
                (popup_items[i].action == ACT_INDICATOR &&
                 !(preferences_shell() & shell_tray_mask(popup_items[i].indicator))) ||
                (popup_items[i].action == ACT_TASKBAR_ICONS_ONLY &&
                 (preferences_ux() & CIEL_UX_TASKBAR_ICONS_ONLY)) ||
                (popup_items[i].action == ACT_TASKBAR_AUTOHIDE &&
                 (preferences_ux() & CIEL_UX_TASKBAR_AUTOHIDE));
            if (checked) {
                color_t ink = hot ? COLOR_ACCENT_TEXT : COLOR_TEXT;
                for (int j = 0; j < 11; j++)
                    gfx_vline(item.x + 8 + j, item.y + (j < 4 ? 10+j : 18-j), 2, ink);
            } else if (popup_items[i].icon)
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
    if (popup_kind == POPUP_TRAY && shell_indicator_mouse(ev, popup_rect))
        return true;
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
            if ((ev->released & MOUSE_LEFT) && hot >= 0)
                popup_activate(hot);
        }
        return true;
    }
    if (ev->pressed) {
        bool toggle = popup_kind == POPUP_TRAY && (ev->pressed & MOUSE_LEFT) &&
                      rect_contains(shell_tray_item_rect(indicator), ev->x, ev->y);
        shell_popup_close();
        return toggle;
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
    } else if (popup_kind == POPUP_TRAY) {
        if (ev->code == KEY_ESCAPE) {
            shell_popup_close();
            return true;
        }
        if (shell_indicator_key(ev))
            return true;
        shell_popup_close();
    }
    return false;
}

popup_kind_t shell_popup_current(void)
{
    return popup_kind;
}

bool shell_popup_overlaps(rect_t area)
{
    return (popup_kind != POPUP_NONE && !rect_empty(rect_intersect(popup_rect, area))) ||
           (props_open && !rect_empty(rect_intersect(props_rect, area)));
}

bool shell_props_key(const key_event_t *ev)
{
    if (!props_open)
        return false;
    if (ev->code == KEY_ESCAPE || ev->code == KEY_ENTER) {
        bool launch = ev->code == KEY_ENTER;
        char id[CIEL_NAME_MAX];
        strlcpy(id, props_app_id, sizeof(id));
        close_app_props();
        if (launch)
            shell_launch_id(id);
    }
    return true;
}

bool shell_props_mouse(const mouse_event_t *ev)
{
    if (!props_open)
        return false;
    if (ev->pressed & MOUSE_LEFT) {
        if (rect_contains(props_open_btn, ev->x, ev->y)) {
            char id[CIEL_NAME_MAX];
            strlcpy(id, props_app_id, sizeof(id));
            close_app_props();
            shell_launch_id(id);
        } else if (rect_contains(props_close_btn, ev->x, ev->y) ||
                   !rect_contains(props_rect, ev->x, ev->y)) {
            close_app_props();
        }
    }
    return true;
}

void shell_draw_props(void)
{
    if (!props_open)
        return;
    const app_entry_t *app = catalog_find(props_app_id);
    if (!app) {
        close_app_props();
        return;
    }
    const desktop_palette_t *t = desktop_colors;
    bool dark = desktop_dark_mode();
    rect_t r = props_rect;

    gfx_clip_reset();
    gfx_drop_shadow(r, 7, 130);
    widget_panel(r, COLOR_WINDOW_BG, t->frame);

    /* Title header bar */
    gfx_gradient_v(r.x + 1, r.y + 1, r.w - 2, 26, t->gloss, t->title_base);
    gfx_hline(r.x + 1, r.y + 27, r.w - 2, t->frame);
    gfx_text_bold(r.x + 12, r.y + 6, "Application Properties", COLOR_ACCENT_TEXT);

    /* App icon + heading */
    app_icon_draw(r.x + 16, r.y + 40, 48, app);
    gfx_clip_push(rect_make(r.x + 76, r.y + 38, r.w - 92, 54));
    gfx_text_bold(r.x + 76, r.y + 42, app->name ? app->name : app->id, COLOR_TEXT);
    gfx_text(r.x + 76, r.y + 62,
             (app->summary && *app->summary) ? app->summary : "Ciel OS Application",
             COLOR_TEXT_DIM);
    gfx_clip_pop();

    gfx_hline(r.x + 16, r.y + 98, r.w - 32, COLOR_BORDER);

    /* Key-value details */
    static const char *const labels[] = { "ID", "Version", "Category", "Type", "Location" };
    const char *values[5] = {
        app->id ? app->id : "-",
        (app->version && *app->version) ? app->version : "1.0",
        (app->category && *app->category) ? app->category : "Accessories",
        app->personal ? "User-installed application" : "Built-in system application",
        (app->bundle && *app->bundle) ? app->bundle : "-"
    };
    int ry = r.y + 108;
    for (int i = 0; i < 5; i++) {
        gfx_text_bold(r.x + 16, ry, labels[i], COLOR_TEXT_DIM);
        gfx_clip_push(rect_make(r.x + 92, ry, r.w - 108, 18));
        gfx_text(r.x + 92, ry, values[i], COLOR_TEXT);
        gfx_clip_pop();
        ry += 20;
    }

    /* Footer bar with Open & Close buttons */
    int fy = r.y + r.h - 46;
    gfx_fill_rect(r.x + 1, fy, r.w - 2, 45, COLOR_PANEL);
    gfx_hline(r.x + 1, fy, r.w - 2, COLOR_BORDER);
    shell_draw_glossy_pill(props_open_btn, t->bevel, t->button,
                           dark ? t->frame : COLOR_PANEL_LIGHT, t->title);
    widget_text_centered(props_open_btn, "Open", COLOR_TEXT_DARK);
    shell_draw_glossy_pill(props_close_btn, dark ? t->bar_top : COLOR_PANEL_LIGHT,
                           COLOR_PANEL, dark ? t->bevel : COLOR_ACCENT_TEXT, COLOR_BORDER);
    widget_text_centered(props_close_btn, "Close", COLOR_TEXT_DARK);
}
