#include "internal.h"
#include <ciel/device/input.h>
#include <ciel/audio/audio.h>
#include <ciel/gfx/graphics.h>
#include <ciel/mm/memory_policy.h>
#include <ciel/mm/memory.h>
#include <ciel/window_manager.h>
#include <uapi/ciel/settings.h>

void sys_ioctl(regs_t *frame)
{
    if (frame->ebx != 0) {
        frame->eax = (uint32_t)-1;
        return;
    }
    switch (frame->ecx) {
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
        frame->eax = network_settings(frame->ecx, frame->edx);
        return;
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
    case CIEL_IOCTL_DISPLAY_ROOMY:
        frame->eax = memory_policy()->cache_windows && gfx_width() >= 760 &&
                     pmm_free_bytes() >= 4 * 1024 * 1024;
        return;
    case CIEL_IOCTL_DISPLAY_MODE:
        if ((frame->edx != (800u << 16 | 600u) && frame->edx != (1024u << 16 | 768u)) ||
            !gfx_resize(frame->edx >> 16, frame->edx & 0xffffu))
            break;
        mouse_set_bounds(gfx_width(), gfx_height());
        wm_invalidate_all();
        frame->eax = 0;
        return;
    }
    frame->eax = (uint32_t)-1;
}
