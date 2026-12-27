#include "internal.h"
#include <ciel/audio/audio.h>
#include <ciel/mm/memory.h>
#include <ciel/net/net.h>
#include <ciel/preferences.h>
#include <ciel/lib/printf.h>

#define CLOCK_WIDTH     ((preferences_shell() & CIEL_CLOCK_SECONDS) ? 80 : 56)
#define TRAY_ICON_W     22
#define TRAY_MEMORY_W   38
#define TRAY_GAP        3
#define TRAY_WIDTH      (TRAY_ICON_W * 2 + TRAY_MEMORY_W + CLOCK_WIDTH + \
                         TRAY_GAP * 3 + 16)

int shell_tray_width(void)
{
    return TRAY_WIDTH;
}

static rect_t tray_rect(void)
{
    rect_t bar = shell_taskbar_rect();
    return rect_make(bar.w - TRAY_WIDTH - 2, bar.y + 3, TRAY_WIDTH,
                     TASKBAR_HEIGHT - 6);
}

rect_t shell_tray_item_rect(tray_item_t item)
{
    const int widths[TRAY_COUNT] = {
        TRAY_ICON_W, TRAY_ICON_W, TRAY_MEMORY_W, CLOCK_WIDTH,
    };
    rect_t tray = tray_rect();
    int x = tray.x + 6;
    for (int i = 0; i < (int)item; i++)
        x += widths[i] + TRAY_GAP;
    if (item == TRAY_CLOCK)
        x += 4;
    return rect_make(x, tray.y + 1, widths[item], tray.h - 2);
}

static bool network_online(void)
{
    return net_available() && net_config()->configured;
}

void shell_memory_usage(uint32_t *used_kib, uint32_t *total_kib)
{
    *total_kib = (uint32_t)(pmm_total_bytes() / 1024);
    *used_kib = (uint32_t)(pmm_used_bytes() / 1024);
}

static void format_clock(char *buf, size_t size)
{
    rtc_time_t now;
    rtc_read(&now);
    if (now.valid) {
        ksnprintf(buf, size, preferences_shell() & CIEL_CLOCK_SECONDS ? "%02u:%02u:%02u" :
                  "%02u:%02u", now.hour, now.minute, now.second);
    } else {
        uint32_t s = (uint32_t)(timer_ticks() / 1000);
        ksnprintf(buf, size, "%02u:%02u", (s / 3600) % 100, (s / 60) % 60);
    }
}

void shell_draw_tray(void)
{
    rect_t tray = tray_rect();
    shell_draw_bevel_divider(tray.x, tray.y + 2, tray.h - 4);

    rect_t vol = shell_tray_item_rect(TRAY_VOLUME);
    widget_icon(vol.x + 3, vol.y + (vol.h - 16) / 2, 16,
                !audio_available() || audio_is_muted() ? ICON_VOLUME_MUTE
                                                       : ICON_VOLUME);

    rect_t net = shell_tray_item_rect(TRAY_NETWORK);
    widget_icon(net.x + 3, net.y + (net.h - 16) / 2, 16,
                network_online() ? ICON_NETWORK : ICON_NETWORK_OFF);

    rect_t mem = shell_tray_item_rect(TRAY_MEMORY);
    uint32_t used, total;
    shell_memory_usage(&used, &total);
    int gauge_w = mem.w - 6, gauge_h = 8;
    int gx = mem.x + 3, gy = mem.y + (mem.h - gauge_h) / 2;
    int fill = total ? (int)((uint64_t)used * (gauge_w - 2) / total) : 0;
    color_t level = used * 10 >= total * 9 ? COLOR_DANGER :
                    used * 4 >= total * 3 ? RGB(0xe0, 0x9a, 0x38) : COLOR_OK;
    gfx_fill_rect(gx, gy, gauge_w, gauge_h, COLOR_WINDOW_BG);
    gfx_fill_rect(gx + 1, gy + 1, CLAMP(fill, 1, gauge_w - 2), gauge_h - 2,
                  level);
    gfx_rect(gx, gy, gauge_w, gauge_h, COLOR_BORDER);

    char clock[16];
    format_clock(clock, sizeof(clock));
    rect_t c = shell_tray_item_rect(TRAY_CLOCK);
    shell_draw_bevel_divider(c.x - 4, c.y + 2, c.h - 4);
    if (shell_popup_current() == POPUP_CALENDAR)
        shell_draw_glossy_pill(c, desktop_colors->bevel, desktop_colors->button,
                               COLOR_PANEL_LIGHT, COLOR_TITLE_ACTIVE);
    widget_text_centered(c, clock, COLOR_TEXT_DARK);
}

void shell_handle_tray_click(const mouse_event_t *ev, tray_item_t item)
{
    if (ev->wheel && item == TRAY_VOLUME && audio_available()) {
        int volume = CLAMP((int)audio_get_volume() + ev->wheel * 5, 0, 100);
        audio_set_volume((uint8_t)volume);
        if (audio_is_muted() && ev->wheel > 0)
            audio_set_muted(false);
        preferences_audio_changed();
        shell_volume_tooltip();
        shell_damage.taskbar = true;
        return;
    }
    if (ev->pressed & MOUSE_RIGHT) {
        shell_open_tray_menu(ev->x, shell_taskbar_rect().y - 1);
        return;
    }
    if (!(ev->pressed & MOUSE_LEFT))
        return;
    switch (item) {
    case TRAY_NETWORK:
        shell_launch_settings("network");
        break;
    case TRAY_VOLUME:
        if (audio_available()) {
            audio_set_muted(!audio_is_muted());
            preferences_audio_changed();
        } else
            desktop_notify("No sound device found");
        break;
    case TRAY_MEMORY:
        shell_launch_id(APP_TASKMGR);
        break;
    case TRAY_CLOCK:
        shell_open_calendar();
        break;
    default:
        break;
    }
    shell_damage.taskbar = true;
}
