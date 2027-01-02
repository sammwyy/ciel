#include "internal.h"
#include <ciel/audio/audio.h>
#include <ciel/device/battery.h>
#include <ciel/mm/memory.h>
#include <ciel/net/net.h>
#include <ciel/net/wifi.h>
#include <ciel/user_window.h>
#include <ciel/preferences.h>
#include <ciel/lib/printf.h>

#define CLOCK_WIDTH     ((preferences_ux() & CIEL_UX_CLOCK_12H) \
    ? ((preferences_shell() & CIEL_CLOCK_SECONDS) ? 98 : 78) \
    : ((preferences_shell() & CIEL_CLOCK_SECONDS) ? 80 : 56))
#define TRAY_ICON_W     22
#define TRAY_MEMORY_W   38
#define TRAY_GAP        3
static struct {
    window_t *owner;
    ciel_tray_item_t item;
    bool override;
} apps[TRAY_DRIVES - TRAY_APP];
static tray_item_t promoted = TRAY_COUNT;
static int tray_right_edge = -1;

void shell_tray_set_right_edge(int right_x)
{
    tray_right_edge = right_x;
}

static bool application(tray_item_t i) { return i >= TRAY_APP && i < TRAY_DRIVES; }

int shell_tray_register(window_t *win, const ciel_tray_item_t *item)
{
    int slot = -1;
    for (unsigned i = 0; i < ARRAY_SIZE(apps); i++) {
        if (apps[i].owner == win) {
            slot = i;
            break;
        }
        if (item && slot < 0 && !apps[i].owner)
            slot = i;
    }
    if (slot < 0)
        return -1;
    apps[slot].owner = item ? win : NULL;
    if (item)
        apps[slot].item = *item;
    else {
        apps[slot].override = false;
        if (promoted == (tray_item_t)(slot + TRAY_APP))
            promoted = TRAY_COUNT;
    }
    shell_tooltip_hide();
    if (!item && (shell_tray_active() == TRAY_MORE || shell_popup_current() == POPUP_MENU))
        shell_popup_close();
    shell_damage.taskbar = true;
    shell_damage.popup |= shell_tray_active() == TRAY_MORE;
    return 0;
}

bool shell_tray_exists(tray_item_t item)
{
    if (item == TRAY_BATTERY)
        return battery_status()->packs != 0;
    return item < TRAY_COUNT && (!application(item) || apps[item-TRAY_APP].owner);
}

const char *shell_tray_label(tray_item_t item)
{
    static const char *const names[TRAY_COUNT] = {
        [TRAY_BATTERY]="Battery", [TRAY_MORE]="More icons", [TRAY_DRIVES]="Removable drives",
        [TRAY_LAYOUT]="Keyboard layout", [TRAY_NETWORK]="Network",
        [TRAY_VOLUME]="Volume", [TRAY_MEMORY]="Memory", [TRAY_CLOCK]="Clock"
    };
    if (!application(item))
        return names[item];
    unsigned i = item-TRAY_APP;
    return *apps[i].item.tooltip ? apps[i].item.tooltip : apps[i].owner->title;
}

unsigned shell_tray_mask(tray_item_t item)
{
    if (application(item))
        return CIEL_HIDE_TRAY_APPS;
    if (item == TRAY_BATTERY)
        return CIEL_HIDE_BATTERY;
    if (item == TRAY_CLOCK)
        return CIEL_HIDE_CLOCK;
    return item == TRAY_MORE ? 0 : CIEL_HIDE_DRIVES << (item-TRAY_DRIVES);
}

const char *shell_tray_command(tray_item_t item)
{
    return application(item) ? apps[item-TRAY_APP].item.command : NULL;
}

void shell_tray_reset_apps(void)
{
    promoted = TRAY_COUNT;
    for (unsigned i = 0; i < ARRAY_SIZE(apps); i++)
        apps[i].override = false;
}

void shell_tray_move(tray_item_t item)
{
    if (application(item)) {
        unsigned i = item-TRAY_APP;
        bool show = !shell_tray_item_rect(item).w;
        apps[i].override = show == !!(preferences_shell() & CIEL_HIDE_TRAY_APPS);
        promoted = show ? item : TRAY_COUNT;
        shell_damage.taskbar = true;
    } else
        preferences_set_shell(preferences_shell() ^ shell_tray_mask(item));
}

/* Use the same right-to-left layout for paint, tooltips and input.
 * Leave room for at least two task buttons on a 640-pixel display. */
static int layout(tray_item_t target, rect_t *out)
{
    rect_t bar = shell_taskbar_rect();
    int right = (tray_right_edge >= 0 && tray_right_edge <= gfx_width()) ? tray_right_edge : gfx_width();
    int x = right - 6;
    bool overflow = false;
    for (int slot = TRAY_COUNT-1; slot >= TRAY_MORE; slot--) {
        int i = slot;
        /* Prefer a just-restored application over automatic overflow. */
        if (promoted != TRAY_COUNT && slot >= (int)promoted && slot < TRAY_DRIVES)
            i = slot == TRAY_DRIVES-1 ? (int)promoted : slot+1;
        if (!shell_tray_exists(i) || (i == TRAY_MORE && !overflow))
            continue;
        bool hidden = preferences_shell() & shell_tray_mask(i);
        if (application(i) && apps[i-TRAY_APP].override)
            hidden = !hidden;
        int w = i == TRAY_CLOCK ? CLOCK_WIDTH : i == TRAY_MEMORY ? TRAY_MEMORY_W : TRAY_ICON_W;
        if (hidden || (application(i) && right - (x - w) > gfx_width() - 368)) {
            overflow = true;
            continue;
        }
        x -= w;
        if (out && (int)target == i)
            *out = rect_make(x, bar.y + 4, w, bar.h - 8);
        x -= TRAY_GAP + (i == TRAY_CLOCK ? 4 : 0);
    }
    return right - x + 4;
}

int shell_tray_width(void)
{
    return layout(TRAY_COUNT, NULL);
}

rect_t shell_tray_item_rect(tray_item_t item)
{
    rect_t r = {0};
    layout(item, &r);
    return r;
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
        bool sec = (preferences_shell() & CIEL_CLOCK_SECONDS) != 0;
        if (preferences_ux() & CIEL_UX_CLOCK_12H) {
            unsigned h = now.hour % 12;
            if (!h)
                h = 12;
            const char *ampm = now.hour >= 12 ? "PM" : "AM";
            if (sec)
                ksnprintf(buf, size, "%u:%02u:%02u %s", h, now.minute, now.second, ampm);
            else
                ksnprintf(buf, size, "%u:%02u %s", h, now.minute, ampm);
        } else {
            ksnprintf(buf, size, sec ? "%02u:%02u:%02u" : "%02u:%02u",
                      now.hour, now.minute, now.second);
        }
    } else {
        uint32_t s = (uint32_t)(timer_ticks() / 1000);
        ksnprintf(buf, size, "%02u:%02u", (s / 3600) % 100, (s / 60) % 60);
    }
}

void shell_tray_icon(tray_item_t item, rect_t r)
{
    int x = r.x + (r.w-16)/2, y = r.y + (r.h-16)/2;
    if (application(item)) {
        unsigned i = item-TRAY_APP;
        const char *icon = *apps[i].item.icon ? apps[i].item.icon : apps[i].owner->icon_name;
        if (!widget_icon_name(x, y, 16, icon))
            widget_icon(x, y, 16, ICON_APP);
    } else if (item == TRAY_MORE) {
        for (int j = -5; j <= 5; j++)
            gfx_vline(x+8+j, y+5+(j < 0 ? -j : j), 2, COLOR_TEXT_DARK);
    } else if (item == TRAY_LAYOUT)
        widget_text_centered(r, keyboard_get_layout() == KEYBOARD_LAYOUT_ES ? "ES" : "EN", COLOR_TEXT_DARK);
    else if (item == TRAY_DRIVES)
        widget_icon_name(x, y, 16, "usb");
    else if (item == TRAY_VOLUME)
        widget_icon(x, y, 16, !audio_available() || audio_is_muted() ? ICON_VOLUME_MUTE : ICON_VOLUME);
    else if (item == TRAY_NETWORK) {
        if (wifi_present()) {
            for (int j = 0; j < 4; j++) {
                int h = 4 + j*3;
                gfx_fill_rect(x+j*4, y+15-h, 3, h, network_online() ? COLOR_ACCENT_DARK : COLOR_TEXT_DIM);
            }
        } else
            widget_icon(x, y, 16, network_online() ? ICON_NETWORK : ICON_NETWORK_OFF);
    } else if (item == TRAY_BATTERY) {
        const ciel_battery_t *b = battery_status();
        gfx_rect(x, y+3, 14, 11, COLOR_TEXT_DARK);
        gfx_fill_rect(x+14, y+6, 2, 5, COLOR_TEXT_DARK);
        if (b->flags & CIEL_BATTERY_LEVEL) {
            color_t c = b->percent <= 15 ? COLOR_DANGER : COLOR_OK;
            gfx_fill_rect(x+2, y+5, MAX(1u, (b->percent+5)/10), 7, c);
        } else
            gfx_char(x+3, y, '?', COLOR_TEXT_DARK);
        if (b->flags & CIEL_BATTERY_CHARGING) {
            for (int j = 0; j < 7; j++) {
                gfx_hline(x+8-j/2, y+1+j, 3, COLOR_TEXT_DARK);
                gfx_hline(x+7-j/2, y+8+j, 3, COLOR_TEXT_DARK);
            }
            gfx_hline(x+5, y+7, 6, COLOR_TEXT_DARK);
        } else if (b->flags & CIEL_AC_ONLINE)
            gfx_fill_rect(x+5, y+7, 4, 3, COLOR_TEXT_DARK);
    } else if (item == TRAY_CLOCK && r.w < 50)
        widget_icon(x, y, 16, ICON_CLOCK);
    else if (item == TRAY_CLOCK) {
        char clock[16];
        format_clock(clock, sizeof(clock));
        widget_text_centered(r, clock, COLOR_TEXT_DARK);
    } else if (item == TRAY_MEMORY && r.w < TRAY_MEMORY_W)
        widget_icon(x, y, 16, ICON_MEMORY);
    else if (item == TRAY_MEMORY) {
        uint32_t used, total;
        shell_memory_usage(&used, &total);
        int gauge_w = r.w - 6, gauge_h = 8;
        int gx = r.x + 3, gy = r.y + (r.h - gauge_h) / 2;
        int fill = total ? (int)((uint64_t)used * (gauge_w - 2) / total) : 0;
        color_t level = used * 10 >= total * 9 ? COLOR_DANGER :
                        used * 4 >= total * 3 ? RGB(0xe0, 0x9a, 0x38) : COLOR_OK;
        gfx_fill_rect(gx, gy, gauge_w, gauge_h, COLOR_WINDOW_BG);
        gfx_fill_rect(gx + 1, gy + 1, CLAMP(fill, 1, gauge_w - 2), gauge_h - 2, level);
        gfx_rect(gx, gy, gauge_w, gauge_h, COLOR_BORDER);
    }
}

void shell_battery_text(char *buf, size_t size)
{
    const ciel_battery_t *b = battery_status();
    const char *state = !b->packs ? "No battery" :
                        b->flags & CIEL_BATTERY_CHARGING ? "Charging" :
                        b->flags & CIEL_BATTERY_DISCHARGING ? "On battery" :
                        b->flags & CIEL_AC_ONLINE ? "Plugged in, not charging" : "Not charging";
    if (b->flags & CIEL_BATTERY_LEVEL)
        ksnprintf(buf, size, "%u%% - %s", b->percent, state);
    else
        ksnprintf(buf, size, "%s", state);
}

void shell_draw_tray(void)
{
    rect_t bar = shell_taskbar_rect();
    for (unsigned i = 0; i < TRAY_COUNT; i++) {
        rect_t r = shell_tray_item_rect(i);
        if (!r.w)
            continue;
        if (i == TRAY_CLOCK)
            shell_draw_bevel_divider(r.x - 4, r.y + 2, r.h - 4);
        if (shell_tray_active() == i)
            shell_draw_glossy_pill(r, desktop_colors->bevel, desktop_colors->button,
                                   desktop_dark_mode() ? desktop_colors->frame : COLOR_PANEL_LIGHT,
                                   COLOR_TITLE_ACTIVE);
        shell_tray_icon(i, r);
    }
    (void)bar;
}

void shell_tray_activate(tray_item_t item, rect_t anchor, unsigned button)
{
    if (!shell_tray_exists(item))
        return;
    if (application(item)) {
        unsigned i = item - TRAY_APP;
        shell_popup_close();
        desktop_tray_activate(apps[i].owner, apps[i].item.flags, anchor.x + anchor.w,
                              shell_taskbar_rect().y - 2, button);
    } else if (button == MOUSE_RIGHT)
        shell_open_tray_menu(anchor.x, shell_taskbar_rect().y - 1);
    else
        shell_open_indicator(item, anchor);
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
        if (item == TRAY_MORE)
            shell_open_tray_menu(ev->x, shell_taskbar_rect().y - 1);
        else
            shell_open_indicator_menu(item, ev->x, shell_taskbar_rect().y - 1);
    } else if (ev->pressed & MOUSE_LEFT)
        shell_tray_activate(item, shell_tray_item_rect(item), MOUSE_LEFT);
}
