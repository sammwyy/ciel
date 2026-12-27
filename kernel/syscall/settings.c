#include "internal.h"
#include <ciel/compositor.h>
#include <ciel/device/input.h>
#include <ciel/audio/audio.h>
#include <ciel/gfx/graphics.h>
#include <ciel/mm/memory_policy.h>
#include <ciel/mm/memory.h>
#include <ciel/window_manager.h>
#include <ciel/user_window.h>
#include <uapi/ciel/settings.h>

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
    case CIEL_IOCTL_WINDOW_DIALOG: {
        char icon[CIEL_ICON_KEY_MAX];
        if (!copy_string(frame->edx, icon, sizeof(icon)))
            break;
        frame->eax = desktop_user_window_dialog(process_current_pid(), icon);
        return;
    }
    case CIEL_IOCTL_MOUSE_SPEED_GET:
        frame->eax = mouse_speed();
        return;
    case CIEL_IOCTL_MOUSE_SPEED_SET:
        if (frame->edx < 1 || frame->edx > 4)
            break;
        mouse_set_speed(frame->edx);
        frame->eax = 0;
        return;
    case CIEL_IOCTL_KBD_GET_LAYOUT:
        frame->eax = keyboard_get_layout();
        return;
    case CIEL_IOCTL_KBD_SET_LAYOUT:
        if (frame->edx > CIEL_KBD_ES)
            break;
        keyboard_set_layout(frame->edx == CIEL_KBD_US ? KEYBOARD_LAYOUT_US : KEYBOARD_LAYOUT_ES);
        frame->eax = 0;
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
        frame->eax = 0;
        return;
    }
    case CIEL_IOCTL_NET_GET:
    case CIEL_IOCTL_NET_MANUAL:
    case CIEL_IOCTL_NET_DHCP:
    case CIEL_IOCTL_NET_PING:
    case CIEL_IOCTL_NET_DNS:
    case CIEL_IOCTL_NET_START:
    case CIEL_IOCTL_NET_POLL:
        frame->eax = network_settings(frame);
        return;
    case CIEL_IOCTL_THEME_GET:
        frame->eax = desktop_theme_id();
        return;
    case CIEL_IOCTL_THEME_SET:
        frame->eax = desktop_set_theme(process_current_pid(), frame->edx);
        return;
    case CIEL_IOCTL_THEME_PREVIEW: {
        ciel_theme_preview_t sample;
        if (!copy_from_user(&sample.preset, frame->edx, sizeof(sample.preset)) ||
            sample.preset >= CIEL_THEME_COUNT)
            break;
        sample.colors = desktop_palettes[sample.preset].ui;
        frame->eax = copy_to_user(frame->edx, &sample, sizeof(sample)) ? 0 : -1;
        return;
    }
    case CIEL_IOCTL_WALLPAPER_GET:
        frame->eax = desktop_wallpaper_mode();
        return;
    case CIEL_IOCTL_WALLPAPER:
        if (frame->edx > CIEL_WALLPAPER_GRADIENT)
            break;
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
        return;
    case CIEL_IOCTL_REQUEST_FRAME:
        frame->eax = desktop_request_frame(process_current_pid(), frame->edx);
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
        if (!gfx_resize(mode))
            break;
        mouse_set_bounds(gfx_width(), gfx_height());
        wm_display_changed();
        frame->eax = 0;
        return;
    }
    }
    frame->eax = (uint32_t)-1;
}
