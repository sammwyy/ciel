#ifndef CIEL_SHELL_INTERNAL_H
#define CIEL_SHELL_INTERNAL_H

#include <arch/platform.h>
#include <ciel/desktop.h>
#include <ciel/desktop_shell.h>
#include <ciel/preferences.h>
#include <ciel/window_manager.h>
#include <ciel/lib/string.h>

#define APP_TERMINAL "org.ciel.terminal"
#define APP_FILES    "org.ciel.explorer"
#define APP_TASKMGR  "org.ciel.taskmgr"
#define APP_SETTINGS "org.ciel.control_panel"
#define APP_ABOUT    "org.ciel.about"

typedef enum {
    TRAY_MORE,
    TRAY_APP,
    TRAY_DRIVES = TRAY_APP + 8,
    TRAY_LAYOUT,
    TRAY_NETWORK,
    TRAY_VOLUME,
    TRAY_MEMORY,
    TRAY_BATTERY,
    TRAY_CLOCK,
    TRAY_COUNT,
} tray_item_t;

typedef enum {
    POPUP_NONE,
    POPUP_MENU,
    POPUP_TRAY,
} popup_kind_t;

/* The frame coordinator and event handlers share only invalidation flags. */
typedef struct {
    bool taskbar, menu, popup, overlay_visible;
} shell_damage_t;
extern shell_damage_t shell_damage;

size_t shell_build_desktop_icons(void);
void shell_draw_desktop_icons(void);
int shell_desktop_icon_at(int x, int y);
void shell_desktop_select(int index);
void shell_handle_desktop_click(const mouse_event_t *ev);
bool shell_desktop_icon_key(const key_event_t *ev);
const char *shell_desktop_label(size_t index);
void shell_icons_tick(void);
void shell_open_selected(void);
rect_t shell_taskbar_rect(void);
int shell_taskbar_height(void);
bool shell_taskbar_hidden(void);
void shell_taskbar_autohide_update(int x, int y);
void shell_taskbar_sync_autohide(void);
rect_t shell_start_button_rect(void);
size_t shell_quick_count(void);
rect_t shell_quick_button_rect(size_t index);
rect_t shell_task_button_rect(size_t index);
void shell_draw_glossy_pill(rect_t r, color_t top, color_t bot,
                            color_t shine, color_t border);
void shell_draw_bevel_divider(int x, int y, int h);
void shell_draw_taskbar(void);
bool shell_handle_taskbar_click(const mouse_event_t *ev);
const char *shell_quick_label(size_t index);
rect_t shell_tray_item_rect(tray_item_t item);
void shell_memory_usage(uint32_t *used_kib, uint32_t *total_kib);
void shell_draw_tray(void);
int shell_tray_width(void);
void shell_tray_set_right_edge(int right_x);
void shell_handle_tray_click(const mouse_event_t *ev, tray_item_t item);
const char *shell_tray_label(tray_item_t item);
unsigned shell_tray_mask(tray_item_t item);
void shell_tray_move(tray_item_t item);
void shell_tray_reset_apps(void);
const char *shell_tray_command(tray_item_t item);
void shell_open_indicator_menu(tray_item_t item, int x, int y);
bool shell_tray_exists(tray_item_t item);
void shell_battery_text(char *buf, size_t size);
void shell_tray_icon(tray_item_t item, rect_t r);
void shell_tray_activate(tray_item_t item, rect_t anchor, unsigned button);
tray_item_t shell_tray_active(void);
void shell_open_indicator(tray_item_t item, rect_t anchor);
void shell_draw_indicator(tray_item_t item, rect_t r);
rect_t shell_indicator_size(tray_item_t item);
bool shell_indicator_mouse(const mouse_event_t *ev, rect_t r);
bool shell_indicator_key(const key_event_t *ev);
void shell_indicator_reset(void);
size_t shell_build_menu(void);
rect_t shell_menu_frame_rect(void);
void shell_draw_menu(void);
void shell_menu_toggle(void);
void shell_menu_tick(void);
void shell_open_path(const char *path);
void shell_launch_tool(const char *mode);
void shell_confirm_power(bool logout);
bool shell_power_key(const key_event_t *ev);
bool shell_power_mouse(const mouse_event_t *ev);
void shell_draw_power(void);
bool shell_disk_mouse(const mouse_event_t *ev);
void shell_draw_disk_prompt(void);
void shell_clear_notification(void);
bool shell_menu_mouse(const mouse_event_t *ev);
bool shell_menu_key(const key_event_t *ev);
bool shell_menu_visible(void);
void shell_launch_id(const char *id);
void shell_launch_settings(const char *section);
void shell_launch_role(const char *role);
void shell_draw_notification(void);
bool shell_notification_tick(void);
bool shell_notify_dnd(void);
void shell_notify_dnd_toggle(void);
void shell_notify_history_toggle(void);
bool shell_notify_panel_key(const key_event_t *ev);
bool shell_notify_panel_mouse(const mouse_event_t *ev);
bool shell_locked(void);
void shell_lock_screen(void);
bool shell_lock_key(const key_event_t *ev);
bool shell_lock_mouse(const mouse_event_t *ev);
bool shell_lock_tick(void);
void shell_draw_lock(void);
void shell_screenshot(bool active_window);
void shell_open_clipboard_menu(void);
bool shell_switcher_active(void);
bool shell_switcher_key(const key_event_t *ev);
bool shell_switcher_mouse(const mouse_event_t *ev);
bool shell_switcher_tick(void);
void shell_draw_switcher(void);
void shell_guide_toggle(void);
bool shell_guide_key(const key_event_t *ev);
bool shell_guide_mouse(const mouse_event_t *ev);
void shell_draw_guide(void);
bool shell_popup_key(const key_event_t *ev);
void shell_popup_close(void);
void shell_open_desktop_menu(int x, int y);
void shell_open_icon_menu(int x, int y, const char *name, bool file);
void shell_file_action(unsigned action, const char *name);
void shell_open_window_menu(int x, int y, window_t *win);
void shell_open_app_menu(int x, int y, const char *app_id);
void shell_open_tray_menu(int x, int y);
bool shell_props_key(const key_event_t *ev);
bool shell_props_mouse(const mouse_event_t *ev);
void shell_draw_props(void);
void shell_draw_popup(void);
bool shell_handle_popup_mouse(const mouse_event_t *ev);
popup_kind_t shell_popup_current(void);
rect_t shell_popup_rect(void);
bool shell_popup_overlaps(rect_t area);
void shell_draw_calendar(rect_t r);
void shell_tooltip_hide(void);
void shell_draw_tooltip(void);
bool shell_tooltip_tick(void);
void shell_track_hover(int x, int y);
void shell_volume_tooltip(void);
bool shell_handle_shortcut(const key_event_t *ev);
bool shell_handle_global_key(const key_event_t *ev);
void shell_handle_mouse_event(const mouse_event_t *ev);

#endif
