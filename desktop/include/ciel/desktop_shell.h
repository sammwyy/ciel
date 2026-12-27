#ifndef CIEL_DESKTOP_SHELL_H
#define CIEL_DESKTOP_SHELL_H

#include <ciel/gfx/graphics.h>

void shell_build_desktop(void);
bool shell_logout_requested(void);
/* Returns whether the scene needs repainting. Mouse motion alone only
 * requires a cursor update. */
bool shell_poll_desktop(bool *moved);
void shell_draw_wallpaper(void);
void shell_draw_wallpaper_art(rect_t space);
void shell_damage_overlays(rect_t area);
void shell_draw_overlays(bool full);
bool shell_workspace_clear(void);

#endif
