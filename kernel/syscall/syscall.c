#include <ciel/arch.h>
#include <ciel/audio.h>
#include <ciel/catalog.h>
#include <ciel/console.h>
#include <ciel/fs.h>
#include <ciel/gfx.h>
#include <ciel/kernel.h>
#include <ciel/input.h>
#include <ciel/net.h>
#include <ciel/heap.h>
#include <ciel/memory_policy.h>
#include <ciel/mm.h>
#include <ciel/process.h>
#include <ciel/storage.h>
#include <ciel/tty.h>
#include <ciel/runloop.h>
#include <ciel/sysinfo.h>
#include <ciel/syscall.h>
#include <ciel/string.h>
#include <ciel/window_manager.h>
#include <ciel/user_window.h>
#include <ciel/user_audio.h>
#include <uapi/ciel/desktop.h>
#include <uapi/ciel/settings.h>
#include <uapi/ciel/syscall.h>

extern NORETURN void arch_leave_user(int status);

static uint8_t clipboard[CIEL_CLIPBOARD_MAX];
static uint32_t clipboard_size, clipboard_kind;

static bool copy_user_name(uintptr_t address, size_t length,
                           char path[FS_PATH_MAX])
{
    if (!length || length >= FS_PATH_MAX ||
        !process_user_buffer(address, length, false))
        return false;
    memcpy(path, (const void *)address, length);
    for (size_t i = 0; i < length; i++)
        if (path[i] == '\0')
            return false;
    path[length] = '\0';
    return true;
}

static bool copy_user_path(uintptr_t address, size_t length, char path[FS_PATH_MAX])
{
    char name[FS_PATH_MAX];
    return copy_user_name(address, length, name) &&
           process_location(CIEL_PATH_CWD, name, path);
}

static bool copy_string(uintptr_t address, char *value, size_t capacity)
{
    for (unsigned i = 0; i < capacity; i++) {
        if (address + i < address || !process_user_buffer(address + i, 1, false))
            return false;
        value[i] = *(const char *)(address + i);
        if (!value[i])
            return true;
    }
    return false;
}

static bool copy_user_symbol(uintptr_t address, char value[64])
{
    return copy_string(address, value, 64) && *value;
}

static int location(const regs_t *frame)
{
    char input[FS_PATH_MAX], path[FS_PATH_MAX];
    if ((frame->ecx && !copy_string(frame->ecx, input, sizeof(input))) ||
        !process_location(frame->ebx, frame->ecx ? input : NULL, path))
        return -1;
    size_t length = strlen(path) + 1;
    if (length > frame->esi || !process_user_buffer(frame->edx, length, true))
        return -1;
    memcpy((void *)frame->edx, path, length);
    return 0;
}

static int app_info(const regs_t *frame)
{
    char key[FS_PATH_MAX];
    if (!copy_user_name(frame->ebx, frame->ecx, key) ||
        !process_user_buffer(frame->edx, sizeof(ciel_app_info_t), true))
        return -1;
    const app_entry_t *app;
    if (key[0] == '/') {
        fs_node_t *dir, *bundle;
        if (fs_resolve(fs_root(), key, &dir) != FS_OK ||
            !(app = catalog_owner(dir)) ||
            fs_resolve(fs_root(), app->bundle, &bundle) != FS_OK || dir != bundle)
            return -1;
    } else if (!(app = catalog_find(key))) {
        return -1;
    }
    ciel_app_info_t info;
    catalog_info(app, &info);
    memcpy((void *)frame->edx, &info, sizeof(info));
    return 0;
}

static int handler_request(const regs_t *frame)
{
    ciel_handler_request_t r;
    if (!process_user_buffer(frame->ecx, sizeof(r), false))
        return CIEL_APP_INVALID;
    memcpy(&r, (const void *)frame->ecx, sizeof(r));
    char key[FS_PATH_MAX], id[FS_NAME_MAX], argument[FS_PATH_MAX];
    if ((r.key && !copy_string((uintptr_t)r.key, key, sizeof(key))) ||
        (r.id && !copy_user_symbol((uintptr_t)r.id, id)) ||
        (r.argument && !copy_string((uintptr_t)r.argument, argument, sizeof(argument))))
        return CIEL_APP_INVALID;
    if (frame->ebx != CIEL_HANDLER_LIST && (!r.key || !*key))
        return CIEL_APP_INVALID;
    if (frame->ebx == CIEL_HANDLER_OPEN)
        return process_open(process_cwd(), r.kind, key, r.id ? id : NULL,
                            r.argument ? argument : NULL);
    if (frame->ebx == CIEL_HANDLER_SET) {
        int result = handler_set(r.kind, key, r.id ? id : NULL);
        if (!result)
            desktop_handlers_changed();
        return result;
    }
    ciel_handler_t out;
    if (!process_user_buffer(frame->edx, sizeof(out), true))
        return CIEL_APP_INVALID;
    int result;
    if (frame->ebx == CIEL_HANDLER_LIST)
        result = handler_list(r.index, &out);
    else if (frame->ebx == CIEL_HANDLER_QUERY) {
        if (r.kind == CIEL_DOCUMENT && !process_location(CIEL_PATH_CWD, key, argument))
            return CIEL_APP_INVALID;
        result = handler_query(r.kind, r.kind == CIEL_DOCUMENT ? argument : key,
                               r.index, NULL, &out);
    } else
        return CIEL_APP_INVALID;
    if (result == 1)
        memcpy((void *)frame->edx, &out, sizeof(out));
    return result;
}

static int spawn_user_process(const regs_t *frame)
{
    if (frame->edx == 0 || frame->edx > 16 ||
        !process_user_buffer(frame->esi, frame->edx * sizeof(uint32_t),
                             false))
        return -1;

    char path[FS_PATH_MAX];
    ciel_spawn_io_t io, *actions = NULL;
    if (frame->eax == CIEL_SYS_SPAWN_IO) {
        if (!process_user_buffer(frame->ecx, sizeof(io), false) ||
            !copy_string(frame->ebx, path, sizeof(path)))
            return -1;
        memcpy(&io, (void *)frame->ecx, sizeof(io));
        actions = &io;
    } else if (!copy_user_name(frame->ebx, frame->ecx, path))
        return -1;

    uint32_t addresses[16];
    memcpy(addresses, (const void *)(uintptr_t)frame->esi,
           frame->edx * sizeof(uint32_t));
    char args[4096];
    size_t used = 0;
    const char *argv[16];
    for (size_t i = 0; i < frame->edx; i++) {
        if (!copy_string(addresses[i], args + used, MIN(FS_PATH_MAX, sizeof(args) - used)))
            return -1;
        argv[i] = args + used;
        used += strlen(argv[i]) + 1;
    }

    if (frame->eax == CIEL_SYS_APP_LAUNCH)
        return frame->edx > 2 ? -1 : process_launch(path, process_cwd(),
                                                     frame->edx == 2 ? argv[1] : NULL);
    int error;
    fs_node_t *file = process_command(path, &error);
    return file ? process_spawn_io(file, process_cwd(), frame->edx, argv, actions) : error;
}

static int fs_action(unsigned op, uintptr_t arg, uintptr_t other)
{
    char name[FS_PATH_MAX], path[FS_PATH_MAX], dest[FS_PATH_MAX];
    fs_node_t *node;
    if (!copy_string(arg, name, sizeof(name)) || !*name ||
        !process_location(CIEL_PATH_CWD, name, path))
        return -1;
    switch (op) {
    case CIEL_FS_TOUCH: return fs_touch(fs_root(), path, NULL) ? -1 : 0;
    case CIEL_FS_MKDIRS: return fs_mkdir_p(fs_root(), path, NULL) ? -1 : 0;
    case CIEL_FS_REMOVE_TREE: return fs_remove(fs_root(), path, true) ? -1 : 0;
    case CIEL_FS_COPY:
    case CIEL_FS_MOVE:
        if (!copy_string(other, name, sizeof(name)) || !*name ||
            !process_location(CIEL_PATH_CWD, name, dest))
            return -1;
        return (op == CIEL_FS_COPY ? fs_copy(fs_root(), path, dest, true) :
                                    fs_move(fs_root(), path, dest)) ? -1 : 0;
    case CIEL_FS_MODIFIED:
        return fs_resolve(fs_root(), path, &node) ? -1 : (int)node->modified;
    case CIEL_FS_UNMOUNT:
        if (fs_resolve(fs_root(), path, &node) || !node->vnode.mount ||
            node->vnode.mount->root != node)
            return -1;
        return storage_unmount(node->vnode.mount) ? -1 : 0;
    default: return -1;
    }
}

static int stat_user_path(const regs_t *frame)
{
    char path[FS_PATH_MAX];
    uintptr_t output = frame->edx;
    if (!copy_user_path(frame->ebx, frame->ecx, path) ||
        !process_user_buffer(output, sizeof(ciel_dirent_t), true))
        return -1;
    fs_node_t *node;
    if (fs_resolve(fs_root(), path, &node) != FS_OK)
        return -1;
    ciel_dirent_t entry = {
        .type = node->type == FS_DIR ? CIEL_DIRENT_DIR : CIEL_DIRENT_FILE,
        .size = fs_size(node),
    };
    strlcpy(entry.name, node->name, sizeof(entry.name));
    memcpy((void *)output, &entry, sizeof(entry));
    return 1;
}

void syscall_dispatch(regs_t *frame)
{
    if ((frame->cs & 3) != 3 || !process_active()) {
        frame->eax = (uint32_t)-1;
        return;
    }

    switch (frame->eax) {
    case CIEL_SYS_HANDLER:
        frame->eax = handler_request(frame);
        return;
    case CIEL_SYS_MISSING_LIBRARY:
        if (!*process_missing() || !process_user_buffer(frame->ebx, FS_NAME_MAX, true)) {
            frame->eax = -1;
            return;
        }
        strcpy((char *)frame->ebx, process_missing());
        frame->eax = 0;
        return;
    case CIEL_SYS_ACTIVATION:
        frame->eax = frame->ecx <= FS_PATH_MAX && process_user_buffer(frame->ebx, frame->ecx, true) ?
                     process_activation((char *)frame->ebx, frame->ecx) : -1;
        return;
    case CIEL_SYS_CHDIR: {
        char path[FS_PATH_MAX];
        frame->eax = copy_user_name(frame->ebx, frame->ecx, path) ?
                     process_chdir(path) : -1;
        return;
    }
    case CIEL_SYS_LOCATION:
        frame->eax = location(frame);
        return;
    case CIEL_SYS_APP_INFO:
        frame->eax = app_info(frame);
        return;
    case CIEL_SYS_APP_REFRESH:
        frame->eax = catalog_refresh() ? 0 : (uint32_t)-1;
        if (!frame->eax)
            desktop_handlers_changed();
        return;
    case CIEL_SYS_EXIT:
        arch_leave_user((int)frame->ebx);
    case CIEL_SYS_GETPID:
        frame->eax = process_current_pid();
        return;
    case CIEL_SYS_PAIR:
        frame->eax = process_user_buffer(frame->ebx, 2 * sizeof(int), true) ?
                     process_pair((int *)frame->ebx, frame->ecx != 0) : -1;
        return;
    case CIEL_SYS_DUP:
        frame->eax = process_dup(frame->ebx, frame->ecx);
        return;
    case CIEL_SYS_TTY:
        frame->eax = process_tty(frame->ebx, frame->ecx, frame->edx);
        return;
    case CIEL_SYS_JOB:
        frame->eax = process_job(frame->ebx, frame->ecx);
        return;
    case CIEL_SYS_ENV:
        frame->eax = process_environment((char *)frame->ebx, frame->ecx, frame->edx);
        return;
    case CIEL_SYS_FS_ACTION:
        frame->eax = fs_action(frame->ebx, frame->ecx, frame->edx);
        return;
    case CIEL_SYS_SESSION:
        frame->eax = tty_action(frame->ebx, frame->ecx);
        return;
    case CIEL_SYS_NETWORK: {
        char host[128], path[256];
        frame->eax = frame->ebx <= NET_JOB_HTTP &&
                     copy_string(frame->ecx, host, sizeof(host)) &&
                     copy_string(frame->edx, path, sizeof(path)) &&
                     process_user_buffer(frame->esi, 2048, true) ?
                     process_network(frame, host, path) : -1;
        return;
    }
    case CIEL_SYS_OPENDIR: {
        char path[FS_PATH_MAX];
        frame->eax = copy_user_path(frame->ebx, frame->ecx, path) ? process_opendir(path) : -1;
        return;
    }
    case CIEL_SYS_READDIR:
        frame->eax = process_user_buffer(frame->ecx, sizeof(ciel_dirent_t), true) ?
            process_readdir(frame->ebx, (ciel_dirent_t *)frame->ecx) : -1;
        return;
    case CIEL_SYS_STAT:
        frame->eax = (uint32_t)stat_user_path(frame);
        return;
    case CIEL_SYS_SYSINFO: {
        if (!process_user_buffer(frame->ebx, sizeof(ciel_system_info_t),
                                 true)) {
            frame->eax = (uint32_t)-1;
            return;
        }
        sys_info_t current;
        sys_info_get(&current);
        ciel_system_info_t info = {
            .uptime_ms = current.uptime_ms,
            .memory_total_kib = (uint32_t)(current.mem_total / 1024),
            .memory_free_kib = (uint32_t)(current.mem_free / 1024),
            .screen_width = current.screen_width,
            .screen_height = current.screen_height,
            .fs_nodes = fs_node_count(),
        };
        strlcpy(info.cpu, current.cpu, sizeof(info.cpu));
        strlcpy(info.platform, current.platform, sizeof(info.platform));
        strlcpy(info.clock, current.datetime, sizeof(info.clock));
        memcpy((void *)(uintptr_t)frame->ebx, &info, sizeof(info));
        frame->eax = 0;
        return;
    }
    case CIEL_SYS_IOCTL:
        if (frame->ebx == 0 && frame->ecx == CIEL_IOCTL_KBD_GET_LAYOUT) {
            frame->eax = keyboard_get_layout();
        } else if (frame->ebx == 0 &&
                   frame->ecx == CIEL_IOCTL_KBD_SET_LAYOUT &&
                   frame->edx <= CIEL_KBD_ES) {
            keyboard_set_layout(frame->edx == CIEL_KBD_US ?
                                KEYBOARD_LAYOUT_US : KEYBOARD_LAYOUT_ES);
            frame->eax = 0;
        } else if (frame->ebx == 0 &&
                   frame->ecx == CIEL_IOCTL_AUDIO_GET &&
                   process_user_buffer(frame->edx,
                                       sizeof(ciel_audio_settings_t), true)) {
            ciel_audio_settings_t settings = {
                .volume = audio_get_volume(), .muted = audio_is_muted(),
            };
            memcpy((void *)(uintptr_t)frame->edx, &settings, sizeof(settings));
            frame->eax = 0;
        } else if (frame->ebx == 0 &&
                   frame->ecx == CIEL_IOCTL_AUDIO_SET &&
                   process_user_buffer(frame->edx,
                                       sizeof(ciel_audio_settings_t), false)) {
            ciel_audio_settings_t settings;
            memcpy(&settings, (const void *)(uintptr_t)frame->edx,
                   sizeof(settings));
            if (settings.volume > 100 || settings.muted > 1) {
                frame->eax = (uint32_t)-1;
            } else {
                audio_set_volume((uint8_t)settings.volume);
                audio_set_muted(settings.muted != 0);
                frame->eax = 0;
            }
        } else if (frame->ebx == 0 && frame->ecx == CIEL_IOCTL_NET_GET &&
                   process_user_buffer(frame->edx,
                                       sizeof(ciel_net_settings_t), true)) {
            const net_config_t *config = net_config();
            ciel_net_settings_t settings = {
                .address = config->address, .netmask = config->netmask,
                .gateway = config->gateway, .dns = config->dns,
                .configured = config->configured, .available = net_available(),
            };
            memcpy((void *)(uintptr_t)frame->edx, &settings, sizeof(settings));
            frame->eax = 0;
        } else if (frame->ebx == 0 && frame->ecx == CIEL_IOCTL_NET_MANUAL &&
                   process_user_buffer(frame->edx,
                                       sizeof(ciel_net_settings_t), false)) {
            ciel_net_settings_t settings;
            memcpy(&settings, (const void *)(uintptr_t)frame->edx,
                   sizeof(settings));
            uint32_t inverse = ~settings.netmask;
            frame->eax = settings.address && settings.netmask &&
                !(inverse & (inverse + 1)) &&
                net_configure_manual(settings.address, settings.netmask,
                                     settings.gateway, settings.dns) ?
                0 : (uint32_t)-1;
        } else if (frame->ebx == 0 && frame->ecx == CIEL_IOCTL_NET_DHCP) {
            frame->eax = net_request_dhcp() ? 0 : (uint32_t)-1;
        } else if (frame->ebx == 0 && frame->ecx == CIEL_IOCTL_NET_PING &&
                   frame->edx) {
            uint32_t elapsed = 0;
            frame->eax = net_ping(frame->edx, 250, &elapsed) ?
                         elapsed : (uint32_t)-1;
        } else if (frame->ebx == 0 && frame->ecx == CIEL_IOCTL_NET_DNS &&
                   process_user_buffer(frame->edx,
                                       sizeof(ciel_dns_probe_t), true)) {
            ciel_dns_probe_t probe;
            memcpy(&probe, (const void *)(uintptr_t)frame->edx,
                   sizeof(probe));
            bool valid = false;
            for (unsigned i = 1; i < sizeof(probe.host); i++)
                if (probe.host[i] == '\0') {
                    valid = true;
                    break;
                }
            probe.address = 0;
            frame->eax = valid &&
                net_dns_lookup(probe.host, &probe.address, 500) ?
                0 : (uint32_t)-1;
            memcpy((void *)(uintptr_t)frame->edx, &probe, sizeof(probe));
        } else if (frame->ebx == 0 &&
                   frame->ecx == CIEL_IOCTL_WALLPAPER_GET) {
            frame->eax = desktop_wallpaper_mode();
        } else if (frame->ebx == 0 && frame->ecx == CIEL_IOCTL_WALLPAPER &&
                   frame->edx <= CIEL_WALLPAPER_GRADIENT) {
            if (frame->edx == CIEL_WALLPAPER_SOLID)
                desktop_set_wallpaper(DESKTOP_WALLPAPER_SOLID,
                                      RGB(0x24, 0x35, 0x52),
                                      RGB(0x24, 0x35, 0x52));
            else if (frame->edx == CIEL_WALLPAPER_GRADIENT)
                desktop_set_wallpaper(DESKTOP_WALLPAPER_GRADIENT,
                                      RGB(0x48, 0x2f, 0x70),
                                      RGB(0x16, 0x1b, 0x30));
            else
                desktop_set_wallpaper(DESKTOP_WALLPAPER_DEFAULT,
                                      COLOR_DESKTOP_TOP, COLOR_DESKTOP_BOTTOM);
            frame->eax = 0;
        } else if (frame->ebx == 0 && frame->ecx == CIEL_IOCTL_DISPLAY_ROOMY) {
            frame->eax = memory_policy()->cache_windows && gfx_width() >= 760 &&
                         pmm_free_bytes() >= 4 * 1024 * 1024;
        } else if (frame->ebx == 0 && frame->ecx == CIEL_IOCTL_DISPLAY_MODE &&
                   (frame->edx == (800u << 16 | 600u) ||
                    frame->edx == (1024u << 16 | 768u))) {
            unsigned width = frame->edx >> 16, height = frame->edx & 0xffffu;
            if (gfx_resize(width, height)) {
                mouse_set_bounds(gfx_width(), gfx_height());
                wm_invalidate_all();
                frame->eax = 0;
            } else {
                frame->eax = (uint32_t)-1;
            }
        } else {
            frame->eax = (uint32_t)-1;
        }
        return;
    case CIEL_SYS_RENAME:
    case CIEL_SYS_COPY: {
        char source[FS_PATH_MAX], destination[FS_PATH_MAX];
        if (!copy_user_path(frame->ebx, frame->ecx, source) ||
            !copy_user_path(frame->edx, frame->esi, destination)) {
            frame->eax = (uint32_t)-1;
            return;
        }
        frame->eax = (uint32_t)process_file_transfer(
            source, destination, frame->eax == CIEL_SYS_COPY);
        return;
    }
    case CIEL_SYS_CLIPBOARD_SET:
        if (!frame->ecx || frame->ecx > sizeof(clipboard) ||
            frame->edx < CIEL_CLIPBOARD_TEXT ||
            frame->edx > CIEL_CLIPBOARD_FILE_MOVE ||
            !process_user_buffer(frame->ebx, frame->ecx, false)) {
            frame->eax = (uint32_t)-1;
            return;
        }
        memcpy(clipboard, (const void *)(uintptr_t)frame->ebx, frame->ecx);
        clipboard_size = frame->ecx;
        clipboard_kind = frame->edx;
        frame->eax = 0;
        return;
    case CIEL_SYS_CLIPBOARD_GET:
        if (!clipboard_size || frame->ecx < clipboard_size ||
            !process_user_buffer(frame->ebx, clipboard_size, true) ||
            !process_user_buffer(frame->edx, sizeof(uint32_t), true)) {
            frame->eax = (uint32_t)-1;
            return;
        }
        memcpy((void *)(uintptr_t)frame->ebx, clipboard, clipboard_size);
        *(uint32_t *)(uintptr_t)frame->edx = clipboard_kind;
        frame->eax = clipboard_size;
        return;
    case CIEL_SYS_SEEK: {
        uint64_t pos = process_file_seek((int)frame->ebx,
                                         ((uint64_t)frame->edx << 32) | frame->ecx);
        frame->eax = (uint32_t)pos;
        frame->edx = pos >> 32;
        return;
    }
    case CIEL_SYS_MKDIR:
    case CIEL_SYS_UNLINK: {
        char path[FS_PATH_MAX];
        if (!copy_user_path(frame->ebx, frame->ecx, path)) {
            frame->eax = (uint32_t)-1;
            return;
        }
        frame->eax = (uint32_t)(frame->eax == CIEL_SYS_MKDIR ?
                                 process_file_mkdir(path) :
                                 process_file_unlink(path));
        return;
    }
    case CIEL_SYS_GUI_OPEN: {
        if (!frame->ecx || frame->ecx >= 64 ||
            !process_user_buffer(frame->ebx, frame->ecx, false)) {
            frame->eax = (uint32_t)-1;
            return;
        }
        char title[64];
        memcpy(title, (const void *)(uintptr_t)frame->ebx, frame->ecx);
        title[frame->ecx] = '\0';
        frame->eax = (uint32_t)desktop_user_window_open(process_current_pid(),
                         title, (int)frame->edx, (int)frame->esi);
        return;
    }
    case CIEL_SYS_GUI_CELLS: {
        unsigned columns = frame->esi & 65535, rows = frame->esi >> 16;
        unsigned n = columns * rows;
        frame->eax = n <= CIEL_GUI_TEXT_SIZE && process_user_buffer(frame->ecx, n, false) &&
                     process_user_buffer(frame->edx, n, false) ?
                     desktop_user_window_present(process_current_pid(), frame->ebx,
                         (char *)frame->ecx, n, columns, (uint8_t *)frame->edx) : -1;
        return;
    }
    case CIEL_SYS_GUI_PRESENT:
        if (!frame->edx || frame->edx > CIEL_GUI_TEXT_SIZE ||
            !process_user_buffer(frame->ecx, frame->edx, false)) {
            frame->eax = (uint32_t)-1;
            return;
        }
        frame->eax = (uint32_t)desktop_user_window_present(process_current_pid(),
                            frame->ebx, (const char *)(uintptr_t)frame->ecx,
                            frame->edx, frame->esi, NULL);
        return;
    case CIEL_SYS_GUI_EVENT: {
        if (!process_user_buffer(frame->ecx, sizeof(ciel_gui_event_t), true)) {
            frame->eax = (uint32_t)-1;
            return;
        }
        ciel_gui_event_t event;
        int result = desktop_user_window_next(process_current_pid(), frame->ebx,
                                               &event);
        if (result == 0)
            process_block_gui(frame, frame->ecx);
        if (result > 0)
            memcpy((void *)(uintptr_t)frame->ecx, &event, sizeof(event));
        frame->eax = (uint32_t)result;
        return;
    }
    case CIEL_SYS_GUI_CLOSE:
        frame->eax = (uint32_t)desktop_user_window_close(process_current_pid(),
                                                          frame->ebx);
        return;
    case CIEL_SYS_GUI_BLIT: {
        if (!frame->edx || !frame->esi ||
            frame->edx > CIEL_GUI_IMAGE_WIDTH ||
            frame->esi > CIEL_GUI_IMAGE_HEIGHT ||
            !process_user_buffer(frame->ecx,
                                 frame->edx * frame->esi * sizeof(uint32_t),
                                 false)) {
            frame->eax = (uint32_t)-1;
            return;
        }
        frame->eax = (uint32_t)desktop_user_window_blit(
            process_current_pid(), frame->ebx,
            (const uint32_t *)(uintptr_t)frame->ecx, frame->edx, frame->esi);
        return;
    }
    case CIEL_SYS_GUI_SURFACE_SIZE: {
        ciel_gui_size_t size;
        if (!process_user_buffer(frame->ecx, sizeof(size), true)) {
            frame->eax = (uint32_t)-1;
            return;
        }
        int result = desktop_user_window_size(process_current_pid(),
                                               frame->ebx, &size);
        if (result == 0)
            memcpy((void *)(uintptr_t)frame->ecx, &size, sizeof(size));
        frame->eax = (uint32_t)result;
        return;
    }
    case CIEL_SYS_GUI_SURFACE_CONFIG:
        frame->eax = (uint32_t)desktop_user_window_surface_config(
            process_current_pid(), frame->ebx, frame->ecx, frame->edx);
        return;
    case CIEL_SYS_GUI_SURFACE_TILE: {
        ciel_gui_tile_t tile;
        if (!process_user_buffer(frame->ebx, sizeof(tile), false)) {
            frame->eax = (uint32_t)-1;
            return;
        }
        memcpy(&tile, (const void *)(uintptr_t)frame->ebx, sizeof(tile));
        if (!tile.width || !tile.height ||
            tile.width > CIEL_GUI_TILE_MAX_WIDTH ||
            tile.height > CIEL_GUI_TILE_MAX_HEIGHT ||
            !process_user_buffer(tile.pixels,
                                 (size_t)tile.width * tile.height *
                                     sizeof(uint32_t), false)) {
            frame->eax = (uint32_t)-1;
            return;
        }
        frame->eax = (uint32_t)desktop_user_window_surface_tile(
            process_current_pid(), &tile,
            (const uint32_t *)(uintptr_t)tile.pixels);
        return;
    }
    case CIEL_SYS_GUI_SURFACE_UPDATE:
        frame->eax = (uint32_t)desktop_user_window_surface_update(
            process_current_pid(), frame->ebx, frame->ecx);
        return;
    case CIEL_SYS_ICON: {
        char name[CIEL_ICON_KEY_MAX];
        uint32_t size = frame->ecx;
        if (!size || size > CIEL_ICON_MAX ||
            !copy_string(frame->ebx, name, sizeof(name)) ||
            !process_user_buffer(frame->edx, size * size * sizeof(uint32_t),
                                 true)) {
            frame->eax = (uint32_t)-1;
            return;
        }
        frame->eax = icon_render(name, (int)size,
                                 (uint32_t *)(uintptr_t)frame->edx) ? 0
                                                                    : (uint32_t)-1;
        return;
    }
    case CIEL_SYS_PROCLIST: {
        process_info_t list[PROCESS_MAX];
        size_t count = process_list(list, PROCESS_MAX);
        if (!process_user_buffer(frame->ecx, sizeof(ciel_process_info_t),
                                 true)) {
            frame->eax = (uint32_t)-1;
            return;
        }
        if (frame->ebx >= count) {
            frame->eax = 0;
            return;
        }
        const process_info_t *p = &list[frame->ebx];
        ciel_process_info_t info = {
            .pid = p->pid, .parent_pid = p->parent_pid, .state = p->state,
            .status = p->status, .pages = p->pages,
            .cpu_ms = p->cpu_ticks * (1000u / TIMER_HZ),
        };
        strlcpy(info.executable, p->executable, sizeof(info.executable));
        strlcpy(info.app_id, p->app_id, sizeof(info.app_id));
        memcpy((void *)(uintptr_t)frame->ecx, &info, sizeof(info));
        frame->eax = 1;
        return;
    }
    case CIEL_SYS_TERMINATE:
        frame->eax = frame->ebx && frame->ebx != process_current_pid() &&
                     process_kill(frame->ebx) ? 0 : (uint32_t)-1;
        return;
    case CIEL_SYS_LOADINFO: {
        if (!process_user_buffer(frame->ebx, sizeof(ciel_load_info_t),
                                 true)) {
            frame->eax = (uint32_t)-1;
            return;
        }
        process_info_t list[PROCESS_MAX];
        size_t count = process_list(list, PROCESS_MAX);
        uint32_t user_ticks = 0, user_pages = 0, live = 0;
        for (size_t i = 0; i < count; i++) {
            user_ticks += list[i].cpu_ticks;
            user_pages += list[i].pages;
            live += list[i].state != PROCESS_EXITED;
        }
        heap_stats_t heap;
        heap_get_stats(&heap);
        ciel_load_info_t info = {
            .uptime_ms = (uint32_t)timer_ticks(),
            .idle_ms = kernel_loop_idle_ticks() * (1000u / TIMER_HZ),
            .user_ms = user_ticks * (1000u / TIMER_HZ) + process_retired_ms(),
            .memory_total_kib = (uint32_t)(pmm_total_bytes() / 1024),
            .memory_free_kib = (uint32_t)(pmm_free_bytes() / 1024),
            .heap_total_kib = (uint32_t)(heap.heap_total / 1024),
            .heap_used_kib = (uint32_t)(heap.heap_used / 1024),
            .user_kib = user_pages * 4,
            .processes = live, .process_max = PROCESS_MAX,
        };
        memcpy((void *)(uintptr_t)frame->ebx, &info, sizeof(info));
        frame->eax = 0;
        return;
    }
    case CIEL_SYS_GUI_THEME: {
        unsigned bytes = frame->ecx ? frame->ecx : CIEL_GUI_THEME_V1_SIZE;
        if (bytes != CIEL_GUI_THEME_V1_SIZE &&
            bytes != sizeof(ciel_gui_theme_t)) {
            frame->eax = (uint32_t)-1;
            return;
        }
        ciel_gui_theme_t theme;
        if (!process_user_buffer(frame->ebx, bytes, true)) {
            frame->eax = (uint32_t)-1;
            return;
        }
        desktop_user_window_theme(&theme);
        if (bytes == CIEL_GUI_THEME_V1_SIZE)
            theme.revision = 1;
        memcpy((void *)(uintptr_t)frame->ebx, &theme, bytes);
        frame->eax = 0;
        return;
    }
    case CIEL_SYS_GUI_TIMER:
        frame->eax = (uint32_t)desktop_user_window_timer(
            process_current_pid(), frame->ebx, frame->ecx);
        return;
    case CIEL_SYS_AUDIO_OPEN:
        frame->eax = (uint32_t)user_audio_open(process_current_pid(), frame->ebx);
        return;
    case CIEL_SYS_PCM_OPEN: {
        if (!process_user_buffer(frame->ebx, sizeof(ciel_pcm_format_t), false)) {
            frame->eax = (uint32_t)-1;
            return;
        }
        ciel_pcm_format_t format;
        memcpy(&format, (const void *)(uintptr_t)frame->ebx, sizeof(format));
        frame->eax = (uint32_t)user_audio_open_format(process_current_pid(),
                                                      &format);
        return;
    }
    case CIEL_SYS_AUDIO_WRITE: {
        int frame_bytes = user_audio_frame_bytes(process_current_pid(),
                                                (int)frame->ebx);
        if (!frame->edx || frame->edx > 256 ||
            frame_bytes < 0 ||
            !process_user_buffer(frame->ecx, frame->edx * (size_t)frame_bytes,
                                 false)) {
            frame->eax = (uint32_t)-1;
            return;
        }
        uint8_t samples[256 * 2 * sizeof(int16_t)];
        memcpy(samples, (const void *)(uintptr_t)frame->ecx,
               frame->edx * (size_t)frame_bytes);
        frame->eax = (uint32_t)user_audio_write_raw(
            process_current_pid(), frame->ebx, samples, frame->edx);
        return;
    }
    case CIEL_SYS_AUDIO_CONTROL:
        frame->eax = (uint32_t)user_audio_control(process_current_pid(),
                                                  frame->ebx, frame->ecx);
        return;
    case CIEL_SYS_PCM_WAIT: {
        int ready = user_audio_wait_ready(process_current_pid(),
                                          frame->ebx, frame->ecx);
        if (ready == 0)
            process_block_audio(frame, frame->ecx);
        frame->eax = ready < 0 ? (uint32_t)-1 : 0;
        return;
    }
    case CIEL_SYS_DLOPEN: {
        char name[FS_PATH_MAX];
        if (!copy_user_name(frame->ebx, frame->ecx, name)) {
            frame->eax = (uint32_t)-1;
            return;
        }
        frame->eax = (uint32_t)process_library_open(name, frame->edx);
        return;
    }
    case CIEL_SYS_DLSYM: {
        char name[FS_PATH_MAX];
        if (!copy_user_name(frame->ecx, frame->edx, name)) {
            frame->eax = 0;
            return;
        }
        frame->eax = (uint32_t)process_library_symbol((int)frame->ebx, name);
        return;
    }
    case CIEL_SYS_DLVSYM: {
        char name[64], version[64];
        frame->eax = copy_user_symbol(frame->ecx, name) &&
                     copy_user_symbol(frame->edx, version) ?
                     (uint32_t)process_library_versioned_symbol(
                         (int)frame->ebx, name, version) : 0;
        return;
    }
    case CIEL_SYS_DLCLOSE:
        frame->eax = (uint32_t)process_library_close((int)frame->ebx);
        return;
    case CIEL_SYS_DL_CLOSE_PREPARE:
        frame->eax = (uint32_t)process_library_prepare_close((int)frame->ebx);
        return;
    case CIEL_SYS_DL_CLOSE_FINI_NEXT:
        frame->eax = (uint32_t)process_library_close_finalizer();
        return;
    case CIEL_SYS_DL_INIT_NEXT:
        frame->eax = (uint32_t)process_library_initializer();
        return;
    case CIEL_SYS_DL_FINI_NEXT:
        frame->eax = (uint32_t)process_library_finalizer();
        return;
    case CIEL_SYS_KILL:
        frame->eax = (uint32_t)process_kill_child(frame->ebx);
        return;
    case CIEL_SYS_APP_LAUNCH:
    case CIEL_SYS_SPAWN_IO:
    case CIEL_SYS_SPAWN:
        frame->eax = (uint32_t)spawn_user_process(frame);
        return;
    case CIEL_SYS_WAIT:
    case CIEL_SYS_WAIT_POLL:
        if (frame->ecx &&
            !process_user_buffer(frame->ecx, sizeof(int), true)) {
            frame->eax = (uint32_t)-1;
            return;
        }
        frame->eax = process_wait(frame->ebx, frame->ecx,
                                  frame->eax == CIEL_SYS_WAIT ? frame : NULL);
        return;
    case CIEL_SYS_OPEN: {
        char path[FS_PATH_MAX];
        if (!copy_user_path(frame->ebx, frame->ecx, path)) {
            frame->eax = (uint32_t)-1;
            return;
        }
        frame->eax = (uint32_t)process_file_open(path, frame->edx);
        return;
    }
    case CIEL_SYS_SYNC:
        frame->eax = storage_sync_all() ? (uint32_t)-1 : 0;
        return;
    case CIEL_SYS_CLOSE:
        frame->eax = (uint32_t)process_file_close((int)frame->ebx);
        return;
    case CIEL_SYS_READ:
    case CIEL_SYS_WRITE:
        frame->eax = process_transfer(frame);
        return;
    default:
        frame->eax = (uint32_t)-1;
        return;
    }
}
