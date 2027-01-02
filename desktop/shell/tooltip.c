#include "internal.h"
#include <ciel/audio/audio.h>
#include <ciel/fs/path.h>
#include <ciel/mm/memory.h>
#include <ciel/net/net.h>
#include <ciel/net/wifi.h>
#include <ciel/lib/printf.h>

#define TOOLTIP_DELAY   600

/* Tooltips: the hover target is an opaque id, the text is built lazily. */
static int      hover_target;
static uint64_t hover_since;
static bool     tooltip_visible;
static char     tooltip_text[72];
static rect_t   tooltip_rect;

/* Tooltips */

enum {
    HOVER_NONE  = 0,
    HOVER_TRAY  = 1,    /* + tray_item_t */
    HOVER_QUICK = 50,   /* + quick launch index */
    HOVER_TASK  = 100,  /* + task button index */
    HOVER_ICON  = 1 << 30, /* + desktop icon index */
};

static int hover_target_at(int x, int y)
{
    if (shell_menu_visible() || shell_popup_current() != POPUP_NONE)
        return HOVER_NONE;
    if (rect_contains(shell_taskbar_rect(), x, y)) {
        for (int i = 0; i < TRAY_COUNT; i++)
            if (rect_contains(shell_tray_item_rect((tray_item_t)i), x, y))
                return HOVER_TRAY + i;
        size_t qcount = shell_quick_count();
        for (size_t i = 0; i < qcount; i++)
            if (rect_contains(shell_quick_button_rect(i), x, y))
                return HOVER_QUICK + (int)i;
        size_t index = 0;
        for (window_t *w = wm_order_first(); w; w = w->order_next) {
            if (!wm_in_taskbar(w))
                continue;
            if (rect_contains(shell_task_button_rect(index), x, y))
                return HOVER_TASK + (int)index;
            index++;
        }
        return HOVER_NONE;
    }
    rect_t space = wm_workspace();
    for (window_t *w = wm_top(); w; w = w->below)
        if (!w->minimized && rect_contains(w->frame, x, y))
            return HOVER_NONE;
    int icon = rect_contains(space, x, y) ? shell_desktop_icon_at(x, y) : -1;
    return icon >= 0 ? HOVER_ICON + icon : HOVER_NONE;
}

static bool tooltip_build(int target)
{
    if (target >= HOVER_ICON) {
        size_t i = (size_t)(target - HOVER_ICON);
        const char *label = shell_desktop_label(i);
        if (!label)
            return false;
        char path[FS_PATH_MAX], destination[FS_PATH_MAX];
        fs_node_t *node;
        path_join(known_path(CIEL_PATH_DESKTOP), label, path, sizeof(path));
        if (!fs_resolve(fs_root(), path, &node) && node->type == FS_SYMLINK &&
            !fs_readlink(node, destination))
            ksnprintf(tooltip_text, sizeof(tooltip_text), "%s -> %s", label, destination);
        else
            strlcpy(tooltip_text, label, sizeof(tooltip_text));
        return true;
    }
    if (target >= HOVER_TASK) {
        size_t index = 0;
        for (window_t *w = wm_order_first(); w; w = w->order_next) {
            if (!wm_in_taskbar(w))
                continue;
            if ((int)index == target - HOVER_TASK) {
                strlcpy(tooltip_text, w->title, sizeof(tooltip_text));
                return true;
            }
            index++;
        }
        return false;
    }
    if (target >= HOVER_QUICK) {
        size_t i = (size_t)(target - HOVER_QUICK);
        if (i >= shell_quick_count())
            return false;
        strlcpy(tooltip_text, shell_quick_label(i), sizeof(tooltip_text));
        return true;
    }
    switch (target - HOVER_TRAY) {
    case TRAY_BATTERY:
        shell_battery_text(tooltip_text, sizeof(tooltip_text));
        return true;
    case TRAY_NETWORK:
        if (!net_available()) {
            strlcpy(tooltip_text, wifi_present() ? "Wi-Fi: not connected" : "No network adapter",
                    sizeof(tooltip_text));
        } else if (!net_config()->configured) {
            strlcpy(tooltip_text, "Network: not connected",
                    sizeof(tooltip_text));
        } else {
            char address[20];
            net_format_address(net_config()->address, address, sizeof(address));
            ksnprintf(tooltip_text, sizeof(tooltip_text), "Network: %s",
                      address);
        }
        return true;
    case TRAY_VOLUME:
        if (!audio_available())
            strlcpy(tooltip_text, "No sound device", sizeof(tooltip_text));
        else
            ksnprintf(tooltip_text, sizeof(tooltip_text),
                      "Volume %u%%%s (wheel adjusts)",
                      audio_get_volume(), audio_is_muted() ? ", muted" : "");
        return true;
    case TRAY_MEMORY: {
        uint32_t used, total;
        shell_memory_usage(&used, &total);
        ksnprintf(tooltip_text, sizeof(tooltip_text),
                  "Memory: %u of %u KiB in use", used, total);
        return true;
    }
    case TRAY_CLOCK: {
        rtc_time_t now;
        rtc_read(&now);
        if (now.valid)
            ksnprintf(tooltip_text, sizeof(tooltip_text),
                      "%04u-%02u-%02u %02u:%02u:%02u", now.year, now.month,
                      now.day, now.hour, now.minute, now.second);
        else
            strlcpy(tooltip_text, "Uptime", sizeof(tooltip_text));
        return true;
    }
    default: {
        int item = target - HOVER_TRAY;
        if (item < 0 || item >= TRAY_COUNT || !shell_tray_exists(item))
            return false;
        strlcpy(tooltip_text, shell_tray_label(item), sizeof(tooltip_text));
        return true;
    }
    }
}

/* Hiding also disarms the hover timer: a tooltip only comes back after the
 * pointer moves onto something again. */
void shell_tooltip_hide(void)
{
    hover_target = HOVER_NONE;
    if (!tooltip_visible)
        return;
    tooltip_visible = false;
    wm_expose_rect(tooltip_rect);
}

static void tooltip_show(int target, int mx, int my)
{
    if (!tooltip_build(target))
        return;
    int w = gfx_text_width(tooltip_text) + 12, h = FONT_H + 6;
    int x = CLAMP(mx - w / 2, 2, gfx_width() - w - 2);
    int y = target < HOVER_ICON ? gfx_height() - TASKBAR_HEIGHT - h - 4
                                : my + 22;
    tooltip_rect = rect_make(x, y, w, h);
    tooltip_visible = true;
    wm_expose_rect(tooltip_rect);
}

void shell_draw_tooltip(void)
{
    if (!tooltip_visible)
        return;
    shell_damage.overlay_visible = true;
    gfx_clip_reset();
    rect_t r = tooltip_rect;
    gfx_fill_rect(r.x, r.y, r.w, r.h, desktop_colors->tooltip);
    gfx_rect(r.x, r.y, r.w, r.h, COLOR_BORDER);
    gfx_text(r.x + 6, r.y + 3, tooltip_text, COLOR_TEXT);
}

void shell_track_hover(int x, int y)
{
    if (preferences_shell() & CIEL_NO_TOOLTIPS)
        return;
    int target = hover_target_at(x, y);
    if (target == hover_target)
        return;
    shell_tooltip_hide();
    hover_target = target;
    hover_since = timer_ticks();
}

bool shell_tooltip_tick(void)
{
    int mx, my;
    /* Tooltip after the pointer rests on something for a moment. */
    if (hover_target && !tooltip_visible &&
        timer_ticks() - hover_since > TOOLTIP_DELAY) {
        mouse_get_position(&mx, &my);
        tooltip_show(hover_target, mx, my);
        return true;
    }
    return false;
}

void shell_volume_tooltip(void)
{
    shell_tooltip_hide();
    hover_target = HOVER_TRAY + TRAY_VOLUME;
    hover_since = timer_ticks() - TOOLTIP_DELAY;
}
