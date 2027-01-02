#ifndef CIEL_DESKTOP_SHELL_H
#define CIEL_DESKTOP_SHELL_H

#include <ciel/gfx/graphics.h>
#include <ciel/device/input.h>
#include <uapi/ciel/desktop.h>

struct window;
int shell_tray_register(struct window *win, const ciel_tray_item_t *item);

int shell_disk_prompt(unsigned pid);
void shell_disk_release(unsigned pid);
bool shell_disk_key(const key_event_t *ev);
void shell_disk_tick(void);
void shell_media_cancel(void);

void shell_build_desktop(void);
void shell_draw_logo(int x, int y);
void shell_preferences_changed(void);
bool shell_logout_requested(void);
/* Returns whether the scene needs repainting. Mouse motion alone only
 * requires a cursor update. */
bool shell_poll_desktop(bool *moved);
void shell_draw_wallpaper(void);
void shell_draw_wallpaper_art(rect_t space);
void shell_damage_overlays(rect_t area);
void shell_draw_overlays(bool full);
bool shell_collect_overlay_rects(rect_t *out, unsigned *count, unsigned max);
void shell_draw_overlays_band(rect_t band);
void shell_clear_overlay_damage(void);
bool shell_workspace_clear(void);
bool shell_drop_folder(int x, int y, char *path);
void shell_icon_release(int x, int y, bool moved);
void shell_open_window_menu(int x, int y, struct window *win);

#endif
