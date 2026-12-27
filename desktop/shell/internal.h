#ifndef CIEL_SHELL_INTERNAL_H
#define CIEL_SHELL_INTERNAL_H

#include <arch/platform.h>
#include <ciel/desktop.h>
#include <ciel/desktop_shell.h>
#include <ciel/preferences.h>
#include <ciel/window_manager.h>
#include <ciel/lib/string.h>

#define QUICK_COUNT     3

#define APP_TERMINAL "org.ciel.terminal"
#define APP_FILES    "org.ciel.explorer"
#define APP_TASKMGR  "org.ciel.taskmgr"
#define APP_SETTINGS "org.ciel.control_panel"
#define APP_ABOUT    "org.ciel.about"

typedef enum {
    TRAY_VOLUME,
    TRAY_NETWORK,
    TRAY_MEMORY,
    TRAY_CLOCK,
    TRAY_COUNT,
} tray_item_t;

typedef enum {
    POPUP_NONE,
    POPUP_MENU,
    POPUP_CALENDAR,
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
const app_entry_t *shell_desktop_icon(size_t index);
rect_t shell_taskbar_rect(void);
rect_t shell_start_button_rect(void);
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
void shell_handle_tray_click(const mouse_event_t *ev, tray_item_t item);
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
void shell_launch_program(const app_entry_t *app);
void shell_draw_notification(void);
bool shell_notification_tick(void);
bool shell_popup_key(const key_event_t *ev);
void shell_popup_close(void);
void shell_open_desktop_menu(int x, int y);
void shell_open_icon_menu(int x, int y, const app_entry_t *app);
void shell_open_window_menu(int x, int y, window_t *win);
void shell_open_tray_menu(int x, int y);
void shell_open_calendar(void);
void shell_draw_popup(void);
bool shell_handle_popup_mouse(const mouse_event_t *ev);
popup_kind_t shell_popup_current(void);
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
