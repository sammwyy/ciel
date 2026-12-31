/* Session hooks when the compositor and its syscall table are not linked. */
#include <ciel/desktop.h>
#include <ciel/desktop_shell.h>
#include <ciel/user_window.h>
#include <ciel/window_manager.h>
#include <uapi/ciel/errors.h>

bool desktop_available(void) { return false; }
bool desktop_activate(uint32_t pid) { return false; }
bool desktop_step(void *ctx) { return false; }
uint64_t desktop_next_wakeup(void) { return UINT64_MAX; }
void desktop_handlers_changed(void) {}
void desktop_pty_ready(uint32_t pid) {}
void desktop_user_window_memory(uint32_t pid, ciel_memory_info_t *info) {}
void desktop_user_window_tool(uint32_t pid, ciel_task_info_t *info) {}
void desktop_user_window_release(uint32_t pid) {}
void desktop_user_window_child_exit(uint32_t pid, uint32_t child, int status) {}
int desktop_user_window_ready(uint32_t pid, int handle) { return -1; }
int desktop_user_window_next(uint32_t pid, int handle, ciel_gui_event_t *event) { return -1; }
void wm_reclaim_cache(size_t target_bytes) {}
void desktop_notify(const char *fmt, ...) {}

/* Never approve raw disk access in the absence of a consent prompt. */
int shell_disk_prompt(unsigned pid) { return CIEL_ERR_ACCESS; }
void shell_disk_release(unsigned pid) {}
void shell_disk_tick(void) {}
bool shell_disk_key(const key_event_t *ev) { return false; }
