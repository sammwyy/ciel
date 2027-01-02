#ifndef CIEL_USER_WINDOW_H
#define CIEL_USER_WINDOW_H

#include <ciel/types.h>
#include <uapi/ciel/desktop.h>

#define GUI_SURFACE_RESERVE (192u * 1024)

/* Trusted compositor service. Handles are scoped to the caller's PID. */
void desktop_user_window_init(void);
int desktop_request_frame(uint32_t pid, int handle);
int desktop_key_edges(uint32_t pid, int handle);
int desktop_confirm_close(uint32_t pid, int handle);
void desktop_frame_tick(uint32_t now);
void desktop_flush_hover(void);
uint64_t desktop_client_deadline(uint64_t frame);
bool desktop_available(void);
bool desktop_activate(uint32_t pid);
void desktop_handlers_changed(void);
struct window;
/* PID owning a userspace window, or 0 for a kernel-side window. */
uint32_t desktop_user_window_pid(const struct window *window);
int desktop_user_window_open(uint32_t pid, const char *title, int width, int height);
int desktop_user_window_dialog(uint32_t pid, const char *icon);
int desktop_user_window_type(uint32_t pid, const ciel_window_type_t *req);
int desktop_user_window_hover(uint32_t pid, int handle, unsigned height);
int desktop_user_tray(uint32_t pid, const ciel_tray_item_t *item);
void desktop_tray_activate(struct window *win, unsigned flags, int x, int y, unsigned button);
int desktop_user_drag(uint32_t pid, int handle, unsigned op, const ciel_drag_request_t *request);
int desktop_user_window_resize(uint32_t pid, int handle, unsigned width, unsigned height);
void desktop_pointer_target(struct window *window, int x, int y, bool pressed);
int desktop_user_window_present(uint32_t pid, int handle, const char *cells,
                                size_t length, size_t columns, const uint8_t *colors);
int desktop_user_window_next(uint32_t pid, int handle, ciel_gui_event_t *event);
int desktop_user_window_ready(uint32_t pid, int handle);
void desktop_user_window_memory(uint32_t pid, ciel_memory_info_t *info);
void desktop_user_window_tool(uint32_t pid, ciel_task_info_t *info);
int desktop_user_window_close(uint32_t pid, int handle);
void desktop_user_window_release(uint32_t pid);
void desktop_pty_ready(uint32_t pid);
void desktop_user_window_child_exit(uint32_t pid, uint32_t child, int status);
int desktop_user_window_blit(uint32_t pid, int handle, const uint32_t *pixels,
                             uint32_t width, uint32_t height);
int desktop_user_window_timer(uint32_t pid, int handle, uint32_t interval_ms);
int desktop_user_window_size(uint32_t pid, int handle,
                             ciel_gui_size_t *size);
int desktop_user_window_surface_config(uint32_t pid, int handle,
                                       uint32_t width, uint32_t height);
int desktop_user_window_surface_tile(uint32_t pid,
                                     const ciel_gui_tile_t *tile,
                                     const uint32_t *pixels);
int desktop_user_window_surface_update(uint32_t pid, int handle,
                                       uint32_t commit);
void desktop_user_window_theme(ciel_gui_theme_t *theme);
unsigned desktop_theme_id(void);
int desktop_set_theme(uint32_t pid, unsigned preset);

#endif
