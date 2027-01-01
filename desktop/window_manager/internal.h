#ifndef CIEL_WM_INTERNAL_H
#define CIEL_WM_INTERNAL_H

#include <ciel/window_manager.h>
#include <uapi/ciel/desktop.h>

#define BUTTON_SIZE TITLEBAR_HEIGHT
#define BUTTON_GAP  0

void wm_invalidate_rect(rect_t r);
void wm_move(window_t *win, int x, int y);
rect_t wm_solid_content(window_t *win);
void wm_forget_window(window_t *win);
window_t *wm_window_at(int x, int y);
void wm_drag_press(window_t *win, int x, int y);
void wm_drag_forget(window_t *win);
void wm_drag_tick(uint64_t now);
int wm_drag_request(window_t *win, unsigned op, const ciel_drag_request_t *request);
void wm_drag_notify(window_t *win, ciel_gui_event_t event);
bool wm_resize_preview(const window_t *win);
bool wm_clean_top(const window_t *win);
bool wm_tiled_client(const window_t *win);
rect_t wm_close_button_rect(const window_t *win);
rect_t wm_maximize_button_rect(const window_t *win);
rect_t wm_minimize_button_rect(const window_t *win);
rect_t wm_resize_grip_rect(const window_t *win);
rect_t wm_titlebar_rect(const window_t *win);
unsigned wm_resize_edges_at(const window_t *win, int x, int y);
bool wm_is_top_corner_cut(int sx, int sy, int w);
bool wm_surface_resize(window_t *win);
void wm_account_graphics(unsigned pid);

#endif
