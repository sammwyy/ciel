#include "internal.h"
#include <ciel/compositor.h>
#include <ciel/desktop.h>
#include <ciel/fs/disk.h>
#include <ciel/device/input.h>
#include <ciel/device/battery.h>
#include <ciel/device/aml.h>
#include <ciel/audio/audio.h>
#include <ciel/gfx/graphics.h>
#include <ciel/mm/memory_policy.h>
#include <ciel/mm/memory.h>
#include <ciel/mm/heap.h>
#include <ciel/preferences.h>
#include <ciel/window_manager.h>
#include <ciel/user_window.h>
#include <uapi/ciel/settings.h>
#include <uapi/ciel/wifi.h>

static bool disk_manager(void)
{
    return !process_disk_access(false) && !strcmp(process_app_id(process_current_pid()), "org.ciel.diskman");
}

static int disk_io(uintptr_t address, bool write)
{
    ciel_disk_io_t io;
    if (process_disk_access(false))
        return CIEL_ERR_ACCESS;
    if (!copy_from_user(&io, address, sizeof(io)))
        return CIEL_ERR_INVALID;
    disk_operation_t *op = process_disk_operation();
    if (!disk_manager() && (!write || !disk_image_format_range(op, &io)))
        return CIEL_ERR_ACCESS;
    block_device_t *d = disk_device(io.device);
    if (!d)
        return CIEL_ERR_DEVICE_REMOVED;
    if (d->operation != op && (write || d->operation))
        return CIEL_ERR_BUSY;
    if (!io.sectors || io.sectors > 4096 / d->sector_size)
        return CIEL_ERR_INVALID;
    unsigned size = io.sectors * d->sector_size;
    uintptr_t buffer = (uintptr_t)io.buffer;
    if (!process_user_buffer(buffer, size, !write))
        return CIEL_ERR_INVALID;
    void *data = kmalloc(size);
    if (!data)
        return CIEL_ERR_NO_MEMORY;
    int r = CIEL_ERR_INVALID;
    if (!write || copy_from_user(data, buffer, size)) {
        r = fs_public_error(disk_transfer(d, io.lba, io.sectors, data, write));
        if (!r && !write && !copy_to_user(buffer, data, size))
            r = CIEL_ERR_INVALID;
    }
    kfree(data);
    return r;
}

void sys_ioctl(regs_t *frame)
{
    if (frame->ecx == CIEL_IOCTL_FILE_SIZE) {
        uint64_t size;
        int r = process_file_size(frame->ebx, &size);
        frame->eax = r ? r : copy_to_user(frame->edx, &size, sizeof(size)) ? 0 : CIEL_ERR_INVALID;
        return;
    }
    if (frame->ecx == CIEL_IOCTL_FILE_SYNC) {
        frame->eax = process_file_sync(frame->ebx);
        return;
    }
    if (frame->ebx != 0) {
        frame->eax = (uint32_t)-1;
        return;
    }
    switch (frame->ecx) {
    case CIEL_IOCTL_DISK_GENERATION:
        frame->eax = block_generation();
        return;
    case CIEL_IOCTL_MEDIA_GET:
        frame->eax = preferences_media();
        return;
    case CIEL_IOCTL_MEDIA_SET:
        if (!disk_manager() || frame->edx > CIEL_MEDIA_IGNORE)
            break;
        preferences_set_media(frame->edx);
        frame->eax = 0;
        return;
    case CIEL_IOCTL_DISK_LIST: {
        ciel_disk_info_t info;
        if (!copy_from_user(&info, frame->edx, sizeof(info)))
            break;
        int status = disk_list(&info, process_disk_operation());
        if (status == 1 && !copy_to_user(frame->edx, &info, sizeof(info)))
            break;
        frame->eax = status;
        return;
    }
    case CIEL_IOCTL_DISK_ACCESS:
        frame->eax = process_disk_access(true);
        return;
    case CIEL_IOCTL_DISK_LOCK: {
        if (!disk_manager()) {
            frame->eax = CIEL_ERR_ACCESS;
            return;
        }
        block_device_t *d = disk_device(frame->edx);
        if (d && (d->protected_disk || d->read_only || d->write_error || !d->write || !d->flush))
            frame->eax = CIEL_ERR_ACCESS;
        else if (d && d->refs)
            frame->eax = CIEL_ERR_BUSY;
        else
            frame->eax = fs_public_error(disk_lock(process_disk_operation(), d));
        return;
    }
    case CIEL_IOCTL_DISK_UNLOCK:
        if (process_disk_access(false)) {
            frame->eax = CIEL_ERR_ACCESS;
            return;
        }
        disk_finish(process_disk_operation());
        frame->eax = 0;
        return;
    case CIEL_IOCTL_DISK_IMAGE: {
        ciel_image_t image;
        const char *id = process_app_id(process_current_pid());
        if (process_disk_access(false) ||
            (strcmp(id, "org.ciel.installer") && strcmp(id, "org.ciel.updater"))) {
            frame->eax = CIEL_ERR_ACCESS;
            return;
        }
        if (!copy_from_user(&image, frame->edx, sizeof(image)) ||
            !process_user_buffer(frame->edx, sizeof(image), true))
            break;
        disk_operation_t *op = process_disk_operation();
        int r = fs_public_error(disk_image(op, &image, !strcmp(id, "org.ciel.updater")));
        if (!r && !copy_to_user(frame->edx, &image, sizeof(image))) {
            disk_finish(op);
            r = CIEL_ERR_INVALID;
        }
        frame->eax = r;
        return;
    }
    case CIEL_IOCTL_DISK_READ:
    case CIEL_IOCTL_DISK_WRITE:
        frame->eax = disk_io(frame->edx, frame->ecx == CIEL_IOCTL_DISK_WRITE);
        return;
    case CIEL_IOCTL_DISK_APPLY: {
        ciel_disk_request_t request;
        if (!disk_manager()) {
            frame->eax = CIEL_ERR_ACCESS;
            return;
        }
        if (!copy_from_user(&request, frame->edx, sizeof(request)))
            break;
        frame->eax = fs_public_error(disk_apply(&request, process_disk_operation()));
        if (!frame->eax)
            block_changed();
        return;
    }
#ifndef CIEL_CONSOLE_ONLY
    case CIEL_IOCTL_TRAY: {
        ciel_tray_item_t item;
        if (!copy_from_user(&item, frame->edx, sizeof(item)))
            break;
        frame->eax = desktop_user_tray(process_current_pid(), &item);
        return;
    }
    case CIEL_IOCTL_WINDOW_DIALOG: {
        char icon[CIEL_ICON_KEY_MAX];
        if (!copy_string(frame->edx, icon, sizeof(icon)))
            break;
        frame->eax = desktop_user_window_dialog(process_current_pid(), icon);
        return;
    }
    case CIEL_IOCTL_WINDOW_TYPE: {
        ciel_window_type_t req;
        if (!copy_from_user(&req, frame->edx, sizeof(req)))
            break;
        frame->eax = desktop_user_window_type(process_current_pid(), &req);
        return;
    }
#endif
    case CIEL_IOCTL_MOUSE_SPEED_GET:
        frame->eax = mouse_speed();
        return;
    case CIEL_IOCTL_MOUSE_SPEED_SET:
        if (frame->edx < 1 || frame->edx > 4)
            break;
        mouse_set_speed(frame->edx);
        preferences_set(PREF_MOUSE, frame->edx);
        frame->eax = 0;
        return;
    case CIEL_IOCTL_KBD_GET_LAYOUT:
        frame->eax = keyboard_get_layout();
        return;
    case CIEL_IOCTL_KBD_SET_LAYOUT:
        if (frame->edx > CIEL_KBD_ES)
            break;
        keyboard_set_layout(frame->edx == CIEL_KBD_US ? KEYBOARD_LAYOUT_US : KEYBOARD_LAYOUT_ES);
        preferences_set(PREF_KEYBOARD, frame->edx);
        frame->eax = 0;
        return;
    case CIEL_IOCTL_IDLE_GET:
        frame->eax = copy_to_user(frame->edx, preferences_idle(), sizeof(ciel_idle_t)) ?
                     0 : CIEL_ERR_INVALID;
        return;
    case CIEL_IOCTL_POWER_GET:
        frame->eax = preferences_power();
        return;
    case CIEL_IOCTL_PANEL_GET:
        frame->eax = copy_to_user(frame->edx, panel_status(), sizeof(ciel_panel_t)) ?
                     0 : CIEL_ERR_INVALID;
        return;
    case CIEL_IOCTL_BRIGHTNESS:
#ifndef CIEL_CONSOLE_ONLY
    case CIEL_IOCTL_IDLE_PREVIEW:
#endif
    case CIEL_IOCTL_IDLE_SET:
    case CIEL_IOCTL_POWER_SET: {
        const char *id = process_app_id(process_current_pid());
        if (!id || strcmp(id, "org.ciel.control_panel"))
            break;
        if (frame->ecx == CIEL_IOCTL_BRIGHTNESS) {
            if (!panel_request(frame->edx))
                break;
        } else if (frame->ecx == CIEL_IOCTL_IDLE_PREVIEW) {
            if (frame->edx > CIEL_SCREEN_OFF)
                break;
#ifndef CIEL_CONSOLE_ONLY
            desktop_idle_preview(frame->edx);
#endif
        } else if (frame->ecx == CIEL_IOCTL_IDLE_SET) {
            ciel_idle_t idle;
            if (!copy_from_user(&idle, frame->edx, sizeof(idle)) || idle.saver > CIEL_SAVER_LOGO ||
                idle.start > CIEL_IDLE_NEVER || idle.sleep > CIEL_IDLE_NEVER)
                break;
            preferences_set_idle(&idle);
        } else {
            if (frame->edx >= CIEL_POWER_COUNT)
                break;
            preferences_set_power(frame->edx);
        }
        frame->eax = 0;
        return;
    }
    case CIEL_IOCTL_BATTERY_GET:
        frame->eax = copy_to_user(frame->edx, battery_status(), sizeof(ciel_battery_t)) ?
                     0 : CIEL_ERR_INVALID;
        return;
    case CIEL_IOCTL_AUDIO_GET: {
        ciel_audio_settings_t settings = {
            .volume = audio_get_volume(), .muted = audio_is_muted(),
        };
        frame->eax = copy_to_user(frame->edx, &settings, sizeof(settings)) ? 0 : -1;
        return;
    }
    case CIEL_IOCTL_AUDIO_SET: {
        ciel_audio_settings_t settings;
        if (!copy_from_user(&settings, frame->edx, sizeof(settings)) ||
            settings.volume > 100 || settings.muted > 1)
            break;
        audio_set_volume((uint8_t)settings.volume);
        audio_set_muted(settings.muted != 0);
        preferences_audio_changed();
        frame->eax = 0;
        return;
    }
    case CIEL_IOCTL_WIFI_STATUS:
    case CIEL_IOCTL_WIFI_JOIN:
    case CIEL_IOCTL_WIFI_LEAVE:
    case CIEL_IOCTL_NET_GET:
    case CIEL_IOCTL_NET_MANUAL:
    case CIEL_IOCTL_NET_DHCP:
    case CIEL_IOCTL_NET_PING:
    case CIEL_IOCTL_NET_DNS:
    case CIEL_IOCTL_NET_DNS6:
    case CIEL_IOCTL_NET_START:
    case CIEL_IOCTL_NET_POLL:
        frame->eax = network_settings(frame);
        return;
#ifndef CIEL_CONSOLE_ONLY
    case CIEL_IOCTL_THEME_GET:
        frame->eax = desktop_theme_id();
        return;
    case CIEL_IOCTL_SHELL_GET:
        frame->eax = preferences_shell();
        return;
    case CIEL_IOCTL_SHELL_SET: {
        const char *id = process_app_id(process_current_pid());
        unsigned mask = frame->edx >> 16, bits = frame->edx & 0xffff;
        if (!id || strcmp(id, "org.ciel.control_panel") || !mask ||
            (mask & ~CIEL_SHELL_MASK) || (bits & ~mask))
            break;
        preferences_set_shell((preferences_shell() & ~mask) | bits);
        frame->eax = 0;
        return;
    }
    case CIEL_IOCTL_UX_GET:
        frame->eax = preferences_ux();
        return;
    case CIEL_IOCTL_UX_SET: {
        const char *id = process_app_id(process_current_pid());
        unsigned mask = frame->edx >> 16, bits = frame->edx & 0xffff;
        if (!id || strcmp(id, "org.ciel.control_panel") || !mask ||
            (mask & ~CIEL_UX_MASK) || (bits & ~mask))
            break;
        preferences_set_ux((preferences_ux() & ~mask) | bits);
        frame->eax = 0;
        return;
    }
    case CIEL_IOCTL_TASKBAR_GET:
        frame->eax = copy_to_user(frame->edx, preferences_taskbar(), sizeof(ciel_taskbar_layout_t))
                         ? 0 : CIEL_ERR_INVALID;
        return;
    case CIEL_IOCTL_TASKBAR_SET: {
        const char *id = process_app_id(process_current_pid());
        ciel_taskbar_layout_t tb;
        if (!id || strcmp(id, "org.ciel.control_panel") ||
            !copy_from_user(&tb, frame->edx, sizeof(tb)) ||
            tb.count == 0 || tb.count > CIEL_TB_MAX_ITEMS ||
            (tb.flags & ~CIEL_TB_FLAG_MASK))
            break;
        bool valid = true;
        for (uint32_t i = 0; i < tb.count; i++) {
            if (tb.items[i].kind == CIEL_TB_ITEM_NONE ||
                tb.items[i].kind >= CIEL_TB_ITEM_KIND_COUNT ||
                tb.items[i].zone >= CIEL_TB_ZONE_COUNT) {
                valid = false;
                break;
            }
        }
        if (!valid)
            break;
        preferences_set_taskbar(&tb);
        frame->eax = 0;
        return;
    }
#endif
    case CIEL_IOCTL_PROFILE_PERSISTENT: {
        fs_node_t *home;
        if (fs_resolve(fs_root(), known_path(CIEL_PATH_HOME), &home))
            break;
        frame->eax = home->vnode.mount != NULL;
        return;
    }
#ifndef CIEL_CONSOLE_ONLY
    case CIEL_IOCTL_THEME_SET:
        frame->eax = desktop_set_theme(process_current_pid(), frame->edx);
        if (!frame->eax)
            preferences_set(PREF_THEME, frame->edx);
        return;
    case CIEL_IOCTL_THEME_PREVIEW: {
        ciel_theme_preview_t sample;
        if (!copy_from_user(&sample.preset, frame->edx, sizeof(sample.preset)))
            break;
        unsigned raw = sample.preset;
        unsigned mode = desktop_dark_mode() ? 1u : 0u;
        if (raw & CIEL_THEME_DARK_BIT) {
            mode = 1u;
            raw &= ~CIEL_THEME_DARK_BIT;
        } else if (raw & CIEL_THEME_LIGHT_BIT) {
            mode = 0u;
            raw &= ~CIEL_THEME_LIGHT_BIT;
        }
        if (raw >= CIEL_THEME_COUNT)
            break;
        sample.colors = desktop_palettes[mode][raw].ui;
        frame->eax = copy_to_user(frame->edx, &sample, sizeof(sample)) ? 0 : -1;
        return;
    }
    case CIEL_IOCTL_WALLPAPER_GET:
        frame->eax = desktop_wallpaper_mode();
        return;
    case CIEL_IOCTL_WALLPAPER_IMAGE: {
        const char *id = process_app_id(process_current_pid());
        ciel_wallpaper_t header;
        if (!id || strcmp(id, "org.ciel.control_panel") ||
            !copy_from_user(&header, frame->edx, sizeof(header)) ||
            !header.width || header.width > CIEL_GUI_IMAGE_WIDTH ||
            !header.height || header.height > CIEL_GUI_IMAGE_HEIGHT)
            break;
        unsigned bytes = header.width * header.height * 4;
        ciel_wallpaper_t *image = kmalloc(sizeof(header) + bytes);
        if (!image) {
            frame->eax = CIEL_ERR_NO_MEMORY;
            return;
        }
        *image = header;
        if (!copy_from_user(image->pixels, frame->edx + sizeof(header), bytes)) {
            kfree(image);
            break;
        }
        frame->eax = fs_public_error(desktop_save_picture(image));
        if (frame->eax)
            kfree(image);
        else
            preferences_set(PREF_BACKGROUND, CIEL_WALLPAPER_PICTURE);
        return;
    }
    case CIEL_IOCTL_WALLPAPER:
        if (frame->edx > CIEL_WALLPAPER_HORIZON || !desktop_set_wallpaper(frame->edx))
            break;
        preferences_set(PREF_BACKGROUND, frame->edx);
        frame->eax = 0;
        return;
    case CIEL_IOCTL_REQUEST_FRAME:
        frame->eax = desktop_request_frame(process_current_pid(), frame->edx);
        return;
    case CIEL_IOCTL_WINDOW_KEY_EDGES:
        frame->eax = desktop_key_edges(process_current_pid(), frame->edx);
        return;
    case CIEL_IOCTL_WINDOW_CONFIRM_CLOSE:
        frame->eax = desktop_confirm_close(process_current_pid(), frame->edx);
        return;
    case CIEL_IOCTL_FRAME_STATS:
        frame->eax = copy_to_user(frame->edx, &frame_stats, sizeof(frame_stats)) ? 0 : -1;
        return;
    case CIEL_IOCTL_SCANOUT_STATS: {
        ciel_scanout_stats_t stats;
        gfx_scanout_stats(&stats);
        stats.timer_irqs = timer_interrupts();
        frame->eax = copy_to_user(frame->edx, &stats, sizeof(stats)) ? 0 : -1;
        return;
    }
    case CIEL_IOCTL_DISPLAY_ROOMY:
        frame->eax = memory_policy()->cache_windows && gfx_width() >= 760 &&
                     pmm_free_bytes() >= 4 * 1024 * 1024;
        return;
    case CIEL_IOCTL_DISPLAY_FIT:
        frame->eax = gfx_fit_status();
        return;
    case CIEL_IOCTL_DISPLAY_LIST: {
        ciel_display_modes_t modes;
        if (!gfx_modes(&modes) || !copy_to_user(frame->edx, &modes, sizeof(modes)))
            break;
        frame->eax = 0;
        return;
    }
    case CIEL_IOCTL_DISPLAY_MODE:
    case CIEL_IOCTL_DISPLAY_APPLY: {
        ciel_display_mode_t mode = {frame->edx >> 16, frame->edx & 0xffffu, 32, 0};
        if (frame->ecx == CIEL_IOCTL_DISPLAY_APPLY &&
            !copy_from_user(&mode, frame->edx, sizeof(mode)))
            break;
        desktop_idle_input(); /* Discard animation coordinates before resizing. */
        if (!mode.width && !mode.height && !mode.bpp && !mode.hz) {
            if (!gfx_set_fit(true))
                break;
            gfx_poll_window(timer_ticks());
        } else if (!gfx_resize(mode))
            break;
        else
            gfx_set_fit(false);
        mouse_set_bounds(gfx_width(), gfx_height());
        wm_display_changed();
        preferences_save_display();
        frame->eax = 0;
        return;
    }
#endif
    }
    frame->eax = (uint32_t)-1;
}
