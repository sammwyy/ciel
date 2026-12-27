#include "internal.h"
#include <ciel/lib/printf.h>

#define NOTIFY_MS       2600

static char   notification[96];
static rect_t notification_rect;
static uint64_t notification_until;

void shell_clear_notification(void)
{
    if (notification[0])
        wm_expose_rect(notification_rect);
    notification[0] = 0;
}

/* Notifications */

static void desktop_notify_str(const char *text)
{
    if (notification[0])
        wm_expose_rect(notification_rect);
    strlcpy(notification, text, sizeof(notification));
    notification_until = timer_ticks() + (preferences_shell() & CIEL_LONG_NOTICES ? 6500 : NOTIFY_MS);
    int width = gfx_text_width(notification) + 48;
    notification_rect = rect_make((gfx_width() - width) / 2,
                                  gfx_height() - TASKBAR_HEIGHT - 52, width, 32);
    wm_expose_rect(notification_rect);
    klog("[note] %s\n", notification);
}

void desktop_notify(const char *fmt, ...)
{
    char    buf[sizeof(notification)];
    va_list ap;
    va_start(ap, fmt);
    kvsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    desktop_notify_str(buf);
}

void shell_draw_notification(void)
{
    if (!notification[0])
        return;
    shell_damage.overlay_visible = true;
    rect_t r = notification_rect;
    gfx_clip_reset();
    widget_panel(r, COLOR_PANEL_LIGHT, COLOR_ACCENT);
    widget_icon(r.x + 8, r.y + 8, 16, ICON_INFO);
    widget_text_centered(rect_make(r.x + 24, r.y, r.w - 32, r.h),
                         notification, COLOR_TEXT);
}

bool shell_notification_tick(void)
{
    /* Notification expiry */
    if (notification[0] && timer_ticks() > notification_until) {
        notification[0] = '\0';
        wm_expose_rect(notification_rect);
        return true;
    }
    return false;
}
