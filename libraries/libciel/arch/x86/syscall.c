#include <ciel/api.h>
#include <ciel/syscall.h>
#include <stddef.h>
#include <stdlib.h>
#include <sys/random.h>
#include "invoke.h"

static unsigned path_length(const char *path)
{
    if (!path)
        return 0;
    unsigned length = 0;
    while (length < CIEL_PATH_MAX && path[length])
        length++;
    return length == CIEL_PATH_MAX ? 0 : length;
}

int ciel_path(unsigned kind, const char *relative, char *out, unsigned capacity)
{
    return invoke4(CIEL_SYS_LOCATION, kind, (unsigned)relative, (unsigned)out, capacity);
}

int ciel_app_info(const char *key, ciel_app_info_t *info)
{
    return invoke(CIEL_SYS_APP_INFO, (unsigned)key, path_length(key), (unsigned)info);
}

int ciel_app_refresh(void)
{
    return invoke(CIEL_SYS_APP_REFRESH, 0, 0, 0);
}

int ciel_app_launch(const char *id, const char *argument)
{
    const char *argv[] = { id, argument };
    return invoke4(CIEL_SYS_APP_LAUNCH, (unsigned)id, path_length(id),
                   argument ? 2 : 1, (unsigned)argv);
}

int ciel_command_resolve(const char *command, char *out, unsigned capacity)
{
    return ciel_path(CIEL_COMMAND_PATH, command, out, capacity);
}

void *ciel_resize_arena(unsigned bytes)
{
    int result = invoke(CIEL_SYS_ARENA, bytes, 0, 0);
    return result > 0 ? (void *)result : NULL;
}

int ciel_replace_file(const char *path, int expected, const void *data, unsigned size)
{
    return invoke4(CIEL_SYS_REPLACE, (unsigned)path, expected, (unsigned)data, size);
}

int ciel_publish_file(const char *path, int expected, int staged)
{
    return invoke(CIEL_SYS_PUBLISH, (unsigned)path, expected, staged);
}

int ciel_file_current(const char *path, int expected)
{
    return invoke(CIEL_SYS_FILE_CURRENT, (unsigned)path, path_length(path), expected);
}

int ciel_open(const char *path)
{
    return ciel_open_flags(path, CIEL_O_RDONLY);
}

int ciel_open_flags(const char *path, unsigned flags)
{
    unsigned length = path_length(path);
    if (!length)
        return -1;
    return invoke(CIEL_SYS_OPEN, (unsigned)path, length, flags);
}

int ciel_mkdir(const char *path)
{
    unsigned length = path_length(path);
    return length ? invoke(CIEL_SYS_MKDIR, (unsigned)path, length, 0) : -1;
}

int ciel_chdir(const char *path)
{
    return invoke(CIEL_SYS_CHDIR, (unsigned)path, path_length(path), 0);
}

int ciel_unlink(const char *path)
{
    unsigned length = path_length(path);
    return length ? invoke(CIEL_SYS_UNLINK, (unsigned)path, length, 0) : -1;
}

int ciel_rename(const char *source, const char *destination)
{
    unsigned a = path_length(source), b = path_length(destination);
    if (!a || !b)
        return -1;
    return invoke4(CIEL_SYS_RENAME, (unsigned)source, a,
                   (unsigned)destination, b);
}

int ciel_copy(const char *source, const char *destination)
{
    unsigned a = path_length(source), b = path_length(destination);
    if (!a || !b)
        return -1;
    return invoke4(CIEL_SYS_COPY, (unsigned)source, a,
                   (unsigned)destination, b);
}

int ciel_clipboard_set(const void *data, unsigned length, unsigned kind)
{
    return invoke(CIEL_SYS_CLIPBOARD_SET, (unsigned)data, length, kind);
}

int ciel_clipboard_get(void *data, unsigned capacity, unsigned *kind)
{
    return invoke(CIEL_SYS_CLIPBOARD_GET, (unsigned)data, capacity,
                  (unsigned)kind);
}

int ciel_sync(void)
{
    return invoke(CIEL_SYS_SYNC, 0, 0, 0);
}

int ciel_close(int fd)
{
    return invoke(CIEL_SYS_CLOSE, (unsigned)fd, 0, 0);
}

int ciel_read(int fd, void *buffer, unsigned length)
{
    return invoke(CIEL_SYS_READ, (unsigned)fd, (unsigned)buffer, length);
}

int ciel_file_size(int fd, uint64_t *size)
{
    return ciel_ioctl(fd, CIEL_IOCTL_FILE_SIZE, (unsigned)size);
}

int64_t ciel_seek(int fd, uint64_t offset)
{
    unsigned low = CIEL_SYS_SEEK, high = offset >> 32;
    __asm__ volatile("int $0x80" : "+a"(low), "+d"(high)
                     : "b"(fd), "c"((unsigned)offset) : "memory");
    return (int64_t)(((uint64_t)high << 32) | low);
}

int ciel_write(int fd, const void *buffer, unsigned length)
{
    return invoke(CIEL_SYS_WRITE, (unsigned)fd, (unsigned)buffer, length);
}

int ciel_spawn(const char *path, unsigned argc, const char *const argv[])
{
    unsigned length = path_length(path);
    if (!length)
        return -1;
    return invoke4(CIEL_SYS_SPAWN, (unsigned)path, length, argc,
                   (unsigned)argv);
}

int ciel_set_fs_base(void *base)
{
    return invoke(CIEL_SYS_SET_FS_BASE, (uintptr_t)base, 0, 0);
}

int ciel_mapping_limit(unsigned kib)
{
    return invoke(CIEL_SYS_MAPPING_LIMIT, kib, 0, 0);
}

int ciel_memory_budget(unsigned total_kib, unsigned graphics_kib, ciel_budget_t *out)
{
    return invoke(CIEL_SYS_MEMORY_BUDGET, total_kib, graphics_kib, (uintptr_t)out);
}

int ciel_wait(int pid, int *status)
{
    return invoke(CIEL_SYS_WAIT, (unsigned)pid, (unsigned)status, 0);
}

int ciel_getpid(void)
{
    return invoke(CIEL_SYS_GETPID, 0, 0, 0);
}

int ciel_opendir(const char *path)
{
    return invoke(CIEL_SYS_OPENDIR, (unsigned)path, path_length(path), 0);
}

int ciel_watch(const char *path)
{
    return invoke(CIEL_SYS_WATCH, (unsigned)path, path_length(path), 0);
}

int ciel_readdir(int fd, ciel_dirent_t *entry)
{
    return invoke(CIEL_SYS_READDIR, fd, (unsigned)entry, 0);
}

int ciel_readdir_dated(int fd, ciel_dirent_t *entry, uint32_t *date)
{
    return invoke(CIEL_SYS_READDIR_DATED, fd, (unsigned)entry, (unsigned)date);
}

int ciel_stat(const char *path, ciel_dirent_t *entry)
{
    unsigned length = path_length(path);
    if (!length)
        return -1;
    return invoke(CIEL_SYS_STAT, (unsigned)path, length, (unsigned)entry);
}

ssize_t getrandom(void *buffer, size_t length, unsigned flags)
{
    if (flags & ~GRND_NONBLOCK)
        return CIEL_ERR_INVALID;
    for (unsigned delay = 1; ; delay *= 2) {
        int n = invoke(CIEL_SYS_GETRANDOM, (unsigned)buffer, length, 0);
        if (n != CIEL_AGAIN || (flags & GRND_NONBLOCK))
            return n;
        if (delay > 32)
            return CIEL_ERR_TIMEOUT;
        int result = ciel_wait_many(NULL, 0, delay);
        if (result < 0)
            return result;
    }
}

int ciel_device_entropy(uint8_t seed[32])
{
    return invoke(CIEL_SYS_DEVICE_ENTROPY, (unsigned)seed, 0, 0);
}

int ciel_wall_time(uint64_t *unix_seconds)
{
    return invoke(CIEL_SYS_WALL_TIME, (unsigned)unix_seconds, 0, 0);
}

int ciel_sysinfo(ciel_system_info_t *info)
{
    return invoke(CIEL_SYS_SYSINFO, (unsigned)info, 0, 0);
}

int ciel_ioctl(int fd, unsigned request, unsigned value)
{
    return invoke(CIEL_SYS_IOCTL, (unsigned)fd, request, value);
}

int ciel_gui_open(const char *title, unsigned width, unsigned height)
{
    unsigned length = path_length(title);
    if (!length)
        return -1;
    return invoke4(CIEL_SYS_GUI_OPEN, (unsigned)title, length, width, height);
}

int ciel_gui_present(int handle, const char *cells, unsigned columns,
                      unsigned rows)
{
    if (!columns || !rows || columns > CIEL_GUI_COLS ||
        rows > CIEL_GUI_ROWS)
        return -1;
    return invoke4(CIEL_SYS_GUI_PRESENT, (unsigned)handle, (unsigned)cells,
                   columns * rows, columns);
}

int ciel_gui_event(int handle, ciel_gui_event_t *event)
{
    return invoke(CIEL_SYS_GUI_EVENT, (unsigned)handle, (unsigned)event, 0);
}

int ciel_gui_close(int handle)
{
    return invoke(CIEL_SYS_GUI_CLOSE, (unsigned)handle, 0, 0);
}

int ciel_gui_blit(int handle, const uint32_t *pixels,
                   unsigned width, unsigned height)
{
    return invoke4(CIEL_SYS_GUI_BLIT, (unsigned)handle, (unsigned)pixels,
                   width, height);
}

int ciel_gui_resize(int handle, unsigned width, unsigned height)
{
    return invoke(CIEL_SYS_GUI_RESIZE, handle, width, height);
}

int ciel_gui_surface_size(int handle, ciel_gui_size_t *size)
{
    return invoke(CIEL_SYS_GUI_SURFACE_SIZE, (unsigned)handle,
                  (unsigned)size, 0);
}

int ciel_gui_surface_config(int handle, unsigned width, unsigned height)
{
    return invoke(CIEL_SYS_GUI_SURFACE_CONFIG, (unsigned)handle,
                  width, height);
}

int ciel_gui_surface_tile(int handle, unsigned x, unsigned y,
                           unsigned width, unsigned height,
                           const uint32_t *pixels)
{
    ciel_gui_tile_t tile = { (uint32_t)handle, x, y, width, height,
                              (uint32_t)(uintptr_t)pixels };
    return invoke(CIEL_SYS_GUI_SURFACE_TILE, (unsigned)&tile, 0, 0);
}

int ciel_gui_surface_update(int handle, unsigned commit)
{
    return invoke(CIEL_SYS_GUI_SURFACE_UPDATE, (unsigned)handle, commit, 0);
}

int ciel_icon(const char *name, unsigned size, uint32_t *pixels)
{
    return invoke(CIEL_SYS_ICON, (unsigned)name, size, (unsigned)pixels);
}

int ciel_preview_get(int fd, uint32_t *pixels, unsigned capacity, unsigned *width, unsigned *height)
{
    if (!width || !height)
        return CIEL_ERR_INVALID;
    int result = invoke4(CIEL_SYS_PREVIEW, fd, (unsigned)pixels, capacity, 0);
    if (result < 0)
        return result;
    *width = result & 65535;
    *height = (unsigned)result >> 16;
    return 0;
}

int ciel_preview_put(int fd, const uint32_t *pixels, unsigned width, unsigned height)
{
    if (!width || width > CIEL_GUI_IMAGE_WIDTH || !height || height > CIEL_GUI_IMAGE_HEIGHT)
        return CIEL_ERR_INVALID;
    return invoke4(CIEL_SYS_PREVIEW, fd, (unsigned)pixels, width * height, width | height << 16);
}

int ciel_proclist(unsigned index, ciel_process_info_t *info)
{
    return invoke(CIEL_SYS_PROCLIST, index, (unsigned)info, 0);
}

int ciel_task_info(unsigned pid, ciel_task_info_t *info)
{
    return invoke(CIEL_SYS_TASK_INFO, pid, (unsigned)info, 0);
}

int ciel_pci_info(unsigned index, ciel_pci_info_t *info)
{
    return invoke(CIEL_SYS_PCI_INFO, index, (unsigned)info, 0);
}

int ciel_terminate(int pid)
{
    return invoke(CIEL_SYS_TERMINATE, (unsigned)pid, 0, 0);
}

int ciel_loadinfo(ciel_load_info_t *info)
{
    return invoke(CIEL_SYS_LOADINFO, (unsigned)info, 0, 0);
}

int ciel_gui_theme(ciel_gui_theme_t *theme)
{
    return invoke(CIEL_SYS_GUI_THEME, (unsigned)theme, sizeof(*theme), 0);
}

int ciel_gui_hover(int handle, unsigned height)
{
    return invoke(CIEL_SYS_GUI_HOVER, handle, height, 0);
}

int ciel_gui_tray(const ciel_tray_item_t *item)
{
    return ciel_ioctl(0, CIEL_IOCTL_TRAY, (uintptr_t)item);
}

static int drag(int handle, unsigned op, unsigned ticket, uintptr_t data, unsigned bytes)
{
    ciel_drag_request_t req = {ticket, data, bytes};
    return invoke(CIEL_SYS_GUI_DRAG, handle, op, (uintptr_t)&req);
}

int ciel_gui_drop_target(int handle, unsigned kinds)
{
    return drag(handle, CIEL_DRAG_TARGET, 0, 0, kinds);
}

int ciel_gui_drag_files(int handle, const char *paths, unsigned bytes)
{
    return drag(handle, CIEL_DRAG_FILES, 0, (uintptr_t)paths, bytes);
}

int ciel_gui_drag_export(int handle)
{
    return drag(handle, CIEL_DRAG_EXPORT, 0, 0, 0);
}

int ciel_gui_drop_read(int handle, unsigned ticket, char *paths, unsigned capacity)
{
    return drag(handle, CIEL_DRAG_READ, ticket, (uintptr_t)paths, capacity);
}

int ciel_gui_drop_folder(int handle, unsigned ticket, const char *directory)
{
    return drag(handle, CIEL_DRAG_FOLDER, ticket, (uintptr_t)directory, path_length(directory) + 1);
}

int ciel_gui_drag_cancel(int handle, unsigned ticket)
{
    return drag(handle, CIEL_DRAG_CANCEL, ticket, 0, 0);
}

int ciel_gui_timer(int handle, unsigned interval_ms)
{
    return invoke(CIEL_SYS_GUI_TIMER, (unsigned)handle, interval_ms, 0);
}

int ciel_audio_open(unsigned sample_rate)
{
    return invoke(CIEL_SYS_AUDIO_OPEN, sample_rate, 0, 0);
}

int ciel_audio_write(int handle, const int16_t *samples, unsigned frames)
{
    return invoke(CIEL_SYS_AUDIO_WRITE, (unsigned)handle,
                  (unsigned)samples, frames);
}

int ciel_audio_control(int handle, unsigned command)
{
    return invoke(CIEL_SYS_AUDIO_CONTROL, (unsigned)handle, command, 0);
}

int ciel_pcm_open(const ciel_pcm_format_t *format)
{
    return invoke(CIEL_SYS_PCM_OPEN, (unsigned)format, 0, 0);
}

int ciel_pcm_write(int handle, const void *data, unsigned frames)
{
    return invoke(CIEL_SYS_AUDIO_WRITE, (unsigned)handle,
                  (unsigned)data, frames);
}

int ciel_pcm_wait(int handle, unsigned maximum_queued_frames)
{
    return invoke(CIEL_SYS_PCM_WAIT, (unsigned)handle,
                  maximum_queued_frames, 0);
}

int ciel_dlopen(const char *name)
{
    return ciel_dlopen_from(name, 0);
}

int ciel_dlopen_from(const char *name, unsigned origin)
{
    unsigned length = path_length(name);
    if (!length)
        return -1;
    int handle = invoke(CIEL_SYS_DLOPEN, (unsigned)name, length, origin);
    if (handle > 0) {
        for (;;) {
            void (*initializer)(void) = (void (*)(void))(unsigned)
                invoke(CIEL_SYS_DL_INIT_NEXT, 0, 0, 0);
            if (!initializer)
                break;
            initializer();
        }
    }
    return handle;
}

int ciel_dlclose(int handle)
{
    int pending = invoke(CIEL_SYS_DL_CLOSE_PREPARE, (unsigned)handle, 0, 0);
    if (pending < 0)
        return -1;
    if (pending)
        for (;;) {
            void (*finalizer)(void) = (void (*)(void))(unsigned)
                invoke(CIEL_SYS_DL_CLOSE_FINI_NEXT, 0, 0, 0);
            if (!finalizer)
                break;
            finalizer();
        }
    return invoke(CIEL_SYS_DLCLOSE, (unsigned)handle, 0, 0);
}

void *ciel_dlsym(int handle, const char *symbol)
{
    unsigned length = path_length(symbol);
    return length ? (void *)invoke(CIEL_SYS_DLSYM, (unsigned)handle,
                                   (unsigned)symbol, length) : 0;
}

void *ciel_dlvsym(int handle, const char *symbol, const char *version)
{
    unsigned symbol_length = path_length(symbol);
    unsigned version_length = path_length(version);
    if (!symbol_length || symbol_length >= 64 ||
        !version_length || version_length >= 64)
        return 0;
    return (void *)invoke(CIEL_SYS_DLVSYM, (unsigned)handle,
                          (unsigned)symbol, (unsigned)version);
}

int ciel_kill(int child_pid)
{
    return invoke(CIEL_SYS_KILL, (unsigned)child_pid, 0, 0);
}

__attribute__((noreturn)) void ciel_exit(int status)
{
    exit(status);
}
