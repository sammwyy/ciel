/* Minimal userspace I/O API. No kernel-private types cross this boundary. */
#ifndef CIEL_API_H
#define CIEL_API_H

#include <ciel/desktop.h>
#include <ciel/display.h>
#include <ciel/audio.h>
#include <ciel/battery.h>
#include <ciel/settings.h>
#include <ciel/session.h>
#include <ciel/syscall.h>
#include <ciel/watch.h>

const char *ciel_strerror(int error);
/* One page-backed arena per process. Failed growth keeps the old contents. */
void *ciel_resize_arena(unsigned bytes);
/* expected = open descriptor for the loaded version, or -1 for create only. */
int ciel_replace_file(const char *path, int expected, const void *data, unsigned size);
/* Like replace_file, but consume a private CIEL_O_STAGED fd in the same
 * directory on success. On failure the caller must still close the fd. */
int ciel_publish_file(const char *path, int expected, int staged);
/* 1 = same name and version (or still absent for -1), 0 = changed. */
int ciel_file_current(const char *path, int expected);
int ciel_open(const char *path);
int ciel_open_flags(const char *path, unsigned flags);
int ciel_mkdir(const char *path);
int ciel_chdir(const char *path);
int ciel_unlink(const char *path);
/* No-overwrite path operations; return CIEL_ERR_EXISTS on collision. */
int ciel_rename(const char *source, const char *destination);
int ciel_copy(const char *source, const char *destination);
int ciel_clipboard_set(const void *data, unsigned length, unsigned kind);
int ciel_clipboard_get(void *data, unsigned capacity, unsigned *kind);
int ciel_close(int fd);
int ciel_sync(void);
int ciel_read(int fd, void *buffer, unsigned length);
/* Absolute offset, or -1 on error. */
int64_t ciel_seek(int fd, uint64_t offset);
int ciel_write(int fd, const void *buffer, unsigned length);
/* Optional relative member; app state directories are created on demand. */
int ciel_path(unsigned kind, const char *relative, char *out, unsigned capacity);
int ciel_path_join(const char *base, const char *path, char *out, unsigned capacity);
int ciel_app_info(const char *id_or_bundle, ciel_app_info_t *info);
int ciel_app_refresh(void);
/* Launch: child PID > 0, reactivated = 0 (do not wait), error < 0. */
int ciel_app_launch(const char *id, const char *argument);
int ciel_open_file(const char *path);
int ciel_open_with(const char *path, const char *id);
int ciel_launch_default(const char *role, const char *argument);
int ciel_activation(char *path, unsigned capacity);
const char *ciel_launch_message(int result);
/* Enumerate from zero or query CIEL_DEFAULT_HANDLER. 1 = item, 0 = end. */
int ciel_handler(unsigned kind, const char *key, unsigned index, ciel_handler_t *out);
int ciel_preference(unsigned index, ciel_handler_t *out);
int ciel_set_default(unsigned kind, const char *key, const char *id_or_null);
int ciel_command_resolve(const char *command, char *out, unsigned capacity);
/* Accepts a command name or an explicit executable path. */
int ciel_spawn(const char *path, unsigned argc, const char *const argv[]);
int ciel_spawn_io(const char *path, unsigned argc, const char *const argv[],
                  const ciel_spawn_io_t *io);
int ciel_pipe(int pair[2]);
int ciel_pty(int pair[2]);
int ciel_channel_create(int pair[2]);
int ciel_message_send(int endpoint, const ciel_message_t *message);
int ciel_message_receive(int endpoint, ciel_message_t *message);
int ciel_shared_create(unsigned bytes);
int ciel_shared_readonly(int fd);
int ciel_shared_size(int fd);
void *ciel_shared_map(int fd, unsigned access);
int ciel_shared_unmap(void *base);
int ciel_dup(int source, int target);
int ciel_tty(int fd, unsigned op, unsigned value);
int ciel_job(unsigned op, int group);
int ciel_wait_poll(int pid, int *status);
/* Non-consuming: ready item count, zero on timeout, or a negative error. */
int ciel_wait_many(ciel_wait_item_t *items, unsigned count, int timeout_ms);
/* Packed NAME=value strings, each including its own NUL. */
int ciel_environment(char *block, unsigned length, int set);
/* Account records contain no verifier. 1 = returned, 0 = end, <0 = error. */
int ciel_account(unsigned index, ciel_user_t *user);
const char *ciel_get_user(void);
const char *ciel_get_home(void);
const char *ciel_get_config_dir(void);
const char *ciel_get_data_dir(void);
const char *ciel_get_cache_dir(void);
int ciel_session(unsigned action, unsigned value);
int ciel_fs_action(unsigned action, const char *path, const char *other);
int ciel_symlink(const char *target, const char *path);
int ciel_readlink(const char *path, char *target, unsigned capacity);
int ciel_network(unsigned action, const char *host, const char *path, char response[2048]);
/* Default IPv4 stream. Use CIEL_NET_READ/CLOSE for input and teardown. */
int ciel_tcp_connect(const char *host_port);
int ciel_tcp_send(const void *bytes, unsigned length);
/* Process-local TCP channels. Channel zero is shared with legacy HTTP/TLS. */
int ciel_tcp_dial(unsigned channel, const char *host_port);
int ciel_tcp_write(unsigned channel, const void *bytes, unsigned length);
int ciel_tcp_read(unsigned channel, void *block); /* CIEL_NET_BLOCK bytes */
int ciel_tcp_close(unsigned channel);
int ciel_http_request(unsigned method, const char *host, const char *path, const char *agent,
                      char response[CIEL_NET_BLOCK]);
int ciel_gui_cells(int handle, const char *cells, const unsigned char *colors,
                   unsigned columns, unsigned rows);
int ciel_wait(int pid, int *status);
int ciel_set_fs_base(void *base);
/* Zero queries; otherwise lower the inherited mapping budget in 4 KiB steps. */
int ciel_mapping_limit(unsigned kib);
/* Zero leaves that ceiling unchanged. Both changes succeed or neither does. */
int ciel_memory_budget(unsigned total_kib, unsigned graphics_kib, ciel_budget_t *out);
int ciel_getpid(void);
int ciel_opendir(const char *path);
/* Read one ciel_file_event_t at a time. EOF means the path was detached. */
int ciel_watch(const char *path);
int ciel_readdir(int fd, ciel_dirent_t *entry);
/* Same iterator; date is YYYYMMDD, or zero if the source has no date. */
int ciel_readdir_dated(int fd, ciel_dirent_t *entry, uint32_t *date);
int ciel_stat(const char *path, ciel_dirent_t *entry);
int ciel_sysinfo(ciel_system_info_t *info);
int ciel_wall_time(uint64_t *unix_seconds);
/* A fresh 32-byte device seed, CIEL_AGAIN if pending, or a negative error. */
int ciel_device_entropy(uint8_t seed[32]);
int ciel_ioctl(int fd, unsigned request, unsigned value);
static inline int ciel_battery_status(ciel_battery_t *out)
{
    return ciel_ioctl(0, CIEL_IOCTL_BATTERY_GET, (unsigned)(uintptr_t)out);
}
static inline int ciel_ipc_bind(const char *name)
{
    return ciel_ioctl(0, CIEL_IOCTL_IPC_BIND, (unsigned)(uintptr_t)name);
}
static inline int ciel_ipc_accept(int listen_fd)
{
    return ciel_ioctl(0, CIEL_IOCTL_IPC_ACCEPT, (unsigned)listen_fd);
}
static inline int ciel_ipc_connect(const char *name)
{
    return ciel_ioctl(0, CIEL_IOCTL_IPC_CONNECT, (unsigned)(uintptr_t)name);
}
static inline unsigned ciel_exit_reason(uint32_t pid)
{
    return (unsigned)ciel_ioctl(0, CIEL_IOCTL_EXIT_REASON, pid);
}
static inline int ciel_klog(const char *line)
{
    return ciel_ioctl(0, CIEL_IOCTL_KLOG, (unsigned)(uintptr_t)line);
}
static inline int ciel_disp_acquire(ciel_disp_info_t *out)
{
    return ciel_ioctl(0, CIEL_IOCTL_DISP_ACQUIRE, (unsigned)(uintptr_t)out);
}
static inline int ciel_disp_release(int restore_console)
{
    return ciel_ioctl(0, CIEL_IOCTL_DISP_RELEASE, restore_console ? 1u : 0u);
}
static inline int ciel_disp_present(ciel_disp_present_t *req)
{
    return ciel_ioctl(0, CIEL_IOCTL_DISP_PRESENT, (unsigned)(uintptr_t)req);
}
static inline int ciel_disp_input(ciel_disp_input_t *out)
{
    return ciel_ioctl(0, CIEL_IOCTL_DISP_INPUT, (unsigned)(uintptr_t)out);
}
static inline int ciel_disp_resize(ciel_disp_resize_t *req)
{
    return ciel_ioctl(0, CIEL_IOCTL_DISP_RESIZE, (unsigned)(uintptr_t)req);
}
static inline int ciel_disp_poll_window(ciel_disp_info_t *out)
{
    return ciel_ioctl(0, CIEL_IOCTL_DISP_POLL_WIN, (unsigned)(uintptr_t)out);
}
static inline int ciel_disp_sleep(int off)
{
    return ciel_ioctl(0, CIEL_IOCTL_DISP_SLEEP, off ? 1u : 0u);
}
static inline int ciel_disp_cursor(const ciel_disp_cursor_t *req)
{
    return ciel_ioctl(0, CIEL_IOCTL_DISP_CURSOR, (unsigned)(uintptr_t)req);
}
static inline int ciel_disp_set_opts(ciel_disp_opts_req_t *req)
{
    return ciel_ioctl(0, CIEL_IOCTL_DISP_SET_OPTS, (unsigned)(uintptr_t)req);
}
int ciel_file_size(int fd, uint64_t *size);
int ciel_gui_open(const char *title, unsigned width, unsigned height);
static inline int ciel_gui_set_type(int handle, unsigned type, int x, int y)
{
    ciel_window_type_t req = { handle, type, x, y, {0} };
    return ciel_ioctl(0, CIEL_IOCTL_WINDOW_TYPE, (unsigned)(uintptr_t)&req);
}
int ciel_gui_present(int handle, const char *cells, unsigned columns,
                      unsigned rows);
int ciel_gui_event(int handle, ciel_gui_event_t *event);
int ciel_gui_close(int handle);
int ciel_gui_blit(int handle, const uint32_t *pixels,
                   unsigned width, unsigned height);
int ciel_gui_timer(int handle, unsigned interval_ms);
/* Track motion in the first `height` client rows; zero disables tracking. */
int ciel_gui_hover(int handle, unsigned height);
/* Add or update one tray item per window. Closing the window removes it. */
int ciel_gui_tray(const ciel_tray_item_t *item);
/* Opt in to CIEL_DROP_FILES and/or CIEL_DROP_EXPORT. A drag starts on a
 * left press in the source window. Begin returns a positive ticket. */
int ciel_gui_drop_target(int handle, unsigned kinds);
int ciel_gui_drag_files(int handle, const char *paths, unsigned bytes);
int ciel_gui_drag_export(int handle);
/* Consume a file list, or a DRAG_SAVE destination followed by the original
 * file list (if any). Returns bytes copied. Exports reply with a directory. */
int ciel_gui_drop_read(int handle, unsigned ticket, char *paths, unsigned capacity);
int ciel_gui_drop_folder(int handle, unsigned ticket, const char *directory);
int ciel_gui_drag_cancel(int handle, unsigned ticket);
int ciel_gui_surface_size(int handle, ciel_gui_size_t *size);
/* Outer dimensions as in ciel_gui_open. The existing handle stays live. */
int ciel_gui_resize(int handle, unsigned width, unsigned height);
int ciel_gui_surface_config(int handle, unsigned width, unsigned height);
int ciel_gui_surface_tile(int handle, unsigned x, unsigned y,
                           unsigned width, unsigned height,
                           const uint32_t *pixels);
int ciel_gui_surface_update(int handle, unsigned commit);
int ciel_gui_theme(ciel_gui_theme_t *theme);
/* Copy a system icon, rendered at size x size, as ARGB words. */
int ciel_icon(const char *name, unsigned size, uint32_t *pixels);
/* Advisory same-user thumbnails. Never use these pixels to verify file contents. */
int ciel_preview_get(int fd, uint32_t *pixels, unsigned capacity, unsigned *width, unsigned *height);
int ciel_preview_put(int fd, const uint32_t *pixels, unsigned width, unsigned height);
int ciel_proclist(unsigned index, ciel_process_info_t *info);
int ciel_process_memory(unsigned pid, ciel_memory_info_t *info);
int ciel_task_info(unsigned pid, ciel_task_info_t *info);
/* Enumerate from zero: 1 = device, 0 = end, negative = error. */
int ciel_pci_info(unsigned index, ciel_pci_info_t *info);
int ciel_terminate(int pid);
int ciel_loadinfo(ciel_load_info_t *info);
int ciel_audio_open(unsigned sample_rate);
int ciel_audio_write(int handle, const int16_t *samples, unsigned frames);
int ciel_audio_control(int handle, unsigned command);
int ciel_pcm_open(const ciel_pcm_format_t *format);
int ciel_pcm_write(int handle, const void *data, unsigned frames);
int ciel_pcm_wait(int handle, unsigned maximum_queued_frames);
int ciel_dlopen(const char *name);
#define CIEL_LIBRARY_SYSTEM 1u
#define CIEL_LIBRARY_BUNDLE 2u
int ciel_dlopen_from(const char *name, unsigned origin);
int ciel_dlclose(int handle);
void *ciel_dlsym(int handle, const char *symbol);
void *ciel_dlvsym(int handle, const char *symbol, const char *version);
int ciel_kill(int child_pid);
__attribute__((noreturn)) void ciel_exit(int status);

#endif /* CIEL_API_H */
