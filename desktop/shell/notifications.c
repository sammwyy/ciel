#include "internal.h"
#include <ciel/lib/printf.h>

#define NOTIFY_MS       2600
#define NOTIFY_HIST_MAX 8

typedef struct {
    char     text[96];
    uint32_t second;
} notify_entry_t;

static char           notification[96];
static char           queued_note[96];
static rect_t         notification_rect;
static uint64_t       notification_until;
static notify_entry_t history[NOTIFY_HIST_MAX];
static size_t         history_count;
static bool           dnd;
static bool           panel_open;
static rect_t         panel_rect;

static rect_t panel_bounds(void)
{
    int w = 340;
    int h = 76 + (int)MAX(1u, (unsigned)history_count) * 24;
    rect_t space = wm_workspace();
    return rect_make(space.w - w - 8, space.h - h - 8, w, h);
}

static rect_t panel_dnd_rect(void)
{
    rect_t r = panel_rect;
    return rect_make(r.x + 10, r.y + r.h - 32, 148, 24);
}

static rect_t panel_clear_rect(void)
{
    rect_t r = panel_rect;
    return rect_make(r.x + r.w - 94, r.y + r.h - 32, 84, 24);
}

static void record_history(const char *text)
{
    if (!text[0])
        return;
    if (history_count < NOTIFY_HIST_MAX)
        history_count++;
    for (size_t i = history_count - 1; i > 0; i--)
        history[i] = history[i - 1];
    strlcpy(history[0].text, text, sizeof(history[0].text));
    history[0].second = (uint32_t)(timer_ticks() / 1000);
}

static void show_toast(const char *text)
{
    if (notification[0])
        wm_expose_rect(notification_rect);
    strlcpy(notification, text, sizeof(notification));
    notification_until = timer_ticks() + (preferences_shell() & CIEL_LONG_NOTICES ? 6500 : NOTIFY_MS);
    int width = gfx_text_width(notification) + 48;
    notification_rect = rect_make((gfx_width() - width) / 2,
                                  gfx_height() - TASKBAR_HEIGHT - 52, width, 32);
    wm_expose_rect(notification_rect);
}

void shell_clear_notification(void)
{
    if (notification[0])
        wm_expose_rect(notification_rect);
    notification[0] = 0;
    queued_note[0] = 0;
    if (panel_open) {
        panel_open = false;
        wm_expose_rect(panel_rect);
    }
}

bool shell_notify_dnd(void)
{
    return dnd;
}

void shell_notify_dnd_toggle(void)
{
    dnd = !dnd;
    if (panel_open)
        wm_expose_rect(panel_rect);
    else if (!dnd)
        show_toast("Do Not Disturb off");
}

void shell_notify_history_toggle(void)
{
    if (panel_open) {
        panel_open = false;
        wm_expose_rect(panel_rect);
        return;
    }
    shell_popup_close();
    panel_rect = panel_bounds();
    panel_open = true;
    wm_expose_rect(panel_rect);
}

bool shell_notify_panel_key(const key_event_t *ev)
{
    if (!panel_open)
        return false;
    if (ev->code == KEY_ESCAPE) {
        shell_notify_history_toggle();
        return true;
    }
    return false;
}

bool shell_notify_panel_mouse(const mouse_event_t *ev)
{
    if (!panel_open)
        return false;
    if (!rect_contains(panel_rect, ev->x, ev->y)) {
        if (ev->pressed) {
            panel_open = false;
            wm_expose_rect(panel_rect);
        }
        return false;
    }
    if (ev->pressed & MOUSE_LEFT) {
        if (rect_contains(panel_dnd_rect(), ev->x, ev->y)) {
            dnd = !dnd;
            wm_expose_rect(panel_rect);
        } else if (rect_contains(panel_clear_rect(), ev->x, ev->y)) {
            history_count = 0;
            wm_expose_rect(panel_rect);
            panel_rect = panel_bounds();
            wm_expose_rect(panel_rect);
        }
    }
    return true;
}

/* Notifications */

static void desktop_notify_str(const char *text)
{
    record_history(text);
    klog("[note] %s\n", text);
    if (panel_open) {
        wm_expose_rect(panel_rect);
        panel_rect = panel_bounds();
        wm_expose_rect(panel_rect);
    }
    if (dnd)
        return;
    if (notification[0] && timer_ticks() < notification_until) {
        strlcpy(queued_note, text, sizeof(queued_note));
        /* Shorten current toast slightly so queued message appears promptly. */
        uint64_t cap = timer_ticks() + 900;
        if (notification_until > cap)
            notification_until = cap;
        return;
    }
    show_toast(text);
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
    if (notification[0]) {
        shell_damage.overlay_visible = true;
        rect_t r = notification_rect;
        gfx_clip_reset();
        widget_panel(r, COLOR_PANEL_LIGHT, COLOR_ACCENT);
        widget_icon(r.x + 8, r.y + 8, 16, ICON_INFO);
        widget_text_centered(rect_make(r.x + 24, r.y, r.w - 32, r.h),
                             notification, COLOR_TEXT);
    }
    if (!panel_open)
        return;
    shell_damage.overlay_visible = true;
    rect_t r = panel_rect;
    gfx_clip_reset();
    widget_panel(r, COLOR_PANEL, desktop_colors->frame);
    gfx_gradient_v(r.x + 1, r.y + 1, r.w - 2, 24, COLOR_TITLE_ACTIVE, COLOR_ACCENT_DARK);
    gfx_text_bold(r.x + 10, r.y + 4, dnd ? "Notifications (DND)" : "Notifications", COLOR_ACCENT_TEXT);

    int y = r.y + 30;
    if (!history_count) {
        gfx_text(r.x + 12, y + 2, "No recent notifications.", COLOR_TEXT_DIM);
    } else {
        gfx_clip_push(rect_make(r.x + 8, y, r.w - 16, r.h - 68));
        for (size_t i = 0; i < history_count; i++) {
            int ry = y + (int)i * 24;
            gfx_fill_rect(r.x + 8, ry, r.w - 16, 22, COLOR_PANEL_LIGHT);
            gfx_rect(r.x + 8, ry, r.w - 16, 22, COLOR_BORDER);
            gfx_text(r.x + 14, ry + 3, history[i].text, COLOR_TEXT_DARK);
        }
        gfx_clip_pop();
    }

    rect_t db = panel_dnd_rect();
    shell_draw_glossy_pill(db, COLOR_PANEL_LIGHT, dnd ? desktop_colors->button : COLOR_PANEL,
                           COLOR_PANEL_LIGHT, dnd ? COLOR_ACCENT_DARK : COLOR_BORDER);
    widget_text_centered(db, dnd ? "DND: On" : "DND: Off", COLOR_TEXT_DARK);

    rect_t cb = panel_clear_rect();
    shell_draw_glossy_pill(cb, COLOR_PANEL_LIGHT, COLOR_PANEL, COLOR_PANEL_LIGHT, COLOR_BORDER);
    widget_text_centered(cb, "Clear", COLOR_TEXT_DARK);
}

bool shell_notification_tick(void)
{
    /* Notification expiry */
    if (notification[0] && timer_ticks() > notification_until) {
        notification[0] = '\0';
        wm_expose_rect(notification_rect);
        if (queued_note[0] && !dnd) {
            char next[sizeof(queued_note)];
            strlcpy(next, queued_note, sizeof(next));
            queued_note[0] = '\0';
            show_toast(next);
        }
        return true;
    }
    return false;
}
