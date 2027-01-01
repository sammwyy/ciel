#include "internal.h"
#include <ciel/lib/printf.h>

#define NOTIFY_MS       2600
#define NOTIFY_HIST_MAX 8
#define PANEL_W         360
#define ROW_H           34
#define SHADOW_PAD      8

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

static rect_t padded(rect_t r)
{
    return rect_make(r.x - SHADOW_PAD, r.y - SHADOW_PAD,
                     r.w + SHADOW_PAD * 2, r.h + SHADOW_PAD * 2);
}

static rect_t panel_bounds(void)
{
    int rows = (int)MAX(1u, (unsigned)history_count);
    int body = history_count ? rows * ROW_H + 12 : 68;
    int h = 34 + body + 48;
    rect_t space = wm_workspace();
    return rect_make(space.x + space.w - PANEL_W - 10,
                     space.y + space.h - h - 10, PANEL_W, h);
}

static rect_t panel_dnd_rect(void)
{
    rect_t r = panel_rect;
    return rect_make(r.x + 12, r.y + r.h - 38, 162, 26);
}

static rect_t panel_clear_rect(void)
{
    rect_t r = panel_rect;
    return rect_make(r.x + r.w - 96, r.y + r.h - 38, 84, 26);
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
        wm_expose_rect(padded(notification_rect));
    strlcpy(notification, text, sizeof(notification));
    notification_until = timer_ticks() + (preferences_shell() & CIEL_LONG_NOTICES ? 6500 : NOTIFY_MS);
    int width = CLAMP(gfx_text_width(notification) + 56, 160, gfx_width() - 40);
    notification_rect = rect_make((gfx_width() - width) / 2,
                                  gfx_height() - TASKBAR_HEIGHT - 56, width, 36);
    wm_expose_rect(padded(notification_rect));
}

void shell_clear_notification(void)
{
    if (notification[0])
        wm_expose_rect(padded(notification_rect));
    notification[0] = 0;
    queued_note[0] = 0;
    if (panel_open) {
        panel_open = false;
        wm_expose_rect(padded(panel_rect));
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
        wm_expose_rect(padded(panel_rect));
    else if (!dnd)
        show_toast("Do Not Disturb off");
}

void shell_notify_history_toggle(void)
{
    if (panel_open) {
        panel_open = false;
        wm_expose_rect(padded(panel_rect));
        return;
    }
    shell_popup_close();
    panel_rect = panel_bounds();
    panel_open = true;
    wm_expose_rect(padded(panel_rect));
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
            wm_expose_rect(padded(panel_rect));
        }
        return false;
    }
    if (ev->pressed & MOUSE_LEFT) {
        if (rect_contains(panel_dnd_rect(), ev->x, ev->y)) {
            dnd = !dnd;
            wm_expose_rect(padded(panel_rect));
        } else if (rect_contains(panel_clear_rect(), ev->x, ev->y)) {
            history_count = 0;
            wm_expose_rect(padded(panel_rect));
            panel_rect = panel_bounds();
            wm_expose_rect(padded(panel_rect));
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
        wm_expose_rect(padded(panel_rect));
        panel_rect = panel_bounds();
        wm_expose_rect(padded(panel_rect));
    }
    if (dnd)
        return;
    if (notification[0] && timer_ticks() < notification_until) {
        strlcpy(queued_note, text, sizeof(queued_note));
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

static void format_age(uint32_t second, char *buf, size_t size)
{
    uint32_t now = (uint32_t)(timer_ticks() / 1000);
    uint32_t diff = now >= second ? now - second : 0;
    if (diff < 5)
        strlcpy(buf, "now", size);
    else if (diff < 60)
        ksnprintf(buf, size, "%us", diff);
    else if (diff < 3600)
        ksnprintf(buf, size, "%um", diff / 60);
    else
        ksnprintf(buf, size, "%uh", diff / 3600);
}

void shell_draw_notification(void)
{
    if (notification[0]) {
        shell_damage.overlay_visible = true;
        rect_t r = notification_rect;
        gfx_clip_reset();
        gfx_drop_shadow(r, 4, 95);
        gfx_fill_rect(r.x, r.y, r.w, r.h, COLOR_PANEL_LIGHT);
        gfx_rect(r.x, r.y, r.w, r.h, desktop_colors->frame);
        gfx_fill_rect(r.x + 1, r.y + 1, 4, r.h - 2, COLOR_ACCENT);
        widget_icon(r.x + 13, r.y + (r.h - 16) / 2, 16, ICON_INFO);
        gfx_clip_push(rect_make(r.x + 36, r.y + 2, r.w - 46, r.h - 4));
        gfx_text(r.x + 36, r.y + (r.h - FONT_H) / 2, notification, COLOR_TEXT);
        gfx_clip_pop();
    }
    if (!panel_open)
        return;
    shell_damage.overlay_visible = true;
    rect_t r = panel_rect;
    gfx_clip_reset();

    gfx_drop_shadow(r, 5, 115);
    gfx_fill_rect(r.x, r.y, r.w, r.h, COLOR_PANEL);
    gfx_rect(r.x, r.y, r.w, r.h, desktop_colors->frame);

    /* Header */
    gfx_gradient_v(r.x + 1, r.y + 1, r.w - 2, 32, COLOR_TITLE_ACTIVE, desktop_colors->title_base);
    gfx_hline(r.x + 1, r.y + 1, r.w - 2, desktop_colors->gloss);
    widget_icon(r.x + 10, r.y + 8, 16, ICON_INFO);
    char heading[32];
    if (history_count)
        ksnprintf(heading, sizeof(heading), "Notifications (%u)", (unsigned)history_count);
    else
        strlcpy(heading, "Notifications", sizeof(heading));
    gfx_text_bold(r.x + 32, r.y + 8, heading, COLOR_ACCENT_TEXT);

    if (dnd) {
        rect_t pill = rect_make(r.x + r.w - 50, r.y + 7, 38, 18);
        gfx_fill_rect(pill.x, pill.y, pill.w, pill.h, COLOR_DANGER);
        int dw = gfx_text_bold_width("DND");
        gfx_text_bold(pill.x + (pill.w - dw) / 2, pill.y + 1, "DND", 0xffffff);
    }

    /* Body list */
    int y = r.y + 40;
    if (!history_count) {
        int cy = y + 18;
        const char *empty = "All caught up - no notifications";
        int ew = gfx_text_width(empty);
        gfx_text(r.x + (r.w - ew) / 2, cy, empty, COLOR_TEXT_DIM);
    } else {
        for (size_t i = 0; i < history_count; i++) {
            int ry = y + (int)i * ROW_H;
            rect_t row = rect_make(r.x + 10, ry, r.w - 20, ROW_H - 4);
            gfx_fill_rect(row.x, row.y, row.w, row.h, COLOR_WINDOW_BG);
            gfx_rect(row.x, row.y, row.w, row.h, COLOR_BORDER);
            gfx_fill_circle(row.x + 12, row.y + row.h / 2, 3,
                            i == 0 ? COLOR_ACCENT : COLOR_TEXT_DIM);

            char age[12];
            format_age(history[i].second, age, sizeof(age));
            int aw = gfx_text_width(age);
            gfx_text(row.x + row.w - aw - 10, row.y + (row.h - FONT_H) / 2, age, COLOR_TEXT_DIM);

            gfx_clip_push(rect_make(row.x + 22, row.y + 2, row.w - aw - 38, row.h - 4));
            gfx_text(row.x + 22, row.y + (row.h - FONT_H) / 2, history[i].text, COLOR_TEXT);
            gfx_clip_pop();
        }
    }

    /* Footer controls */
    int fy = r.y + r.h - 46;
    gfx_hline(r.x + 1, fy, r.w - 2, COLOR_BORDER);

    rect_t db = panel_dnd_rect();
    if (dnd) {
        gfx_gradient_v(db.x + 1, db.y + 1, db.w - 2, db.h - 2, COLOR_ACCENT, COLOR_ACCENT_DARK);
        gfx_rect(db.x, db.y, db.w, db.h, desktop_colors->frame);
        widget_text_centered(db, "Do Not Disturb: On", COLOR_ACCENT_TEXT);
    } else {
        gfx_fill_rect(db.x, db.y, db.w, db.h, COLOR_PANEL_LIGHT);
        gfx_rect(db.x, db.y, db.w, db.h, COLOR_BORDER);
        widget_text_centered(db, "Do Not Disturb: Off", COLOR_TEXT);
    }

    rect_t cb = panel_clear_rect();
    gfx_fill_rect(cb.x, cb.y, cb.w, cb.h, COLOR_PANEL_LIGHT);
    gfx_rect(cb.x, cb.y, cb.w, cb.h, COLOR_BORDER);
    widget_text_centered(cb, "Clear all", history_count ? COLOR_TEXT : COLOR_TEXT_DIM);
}

bool shell_notification_tick(void)
{
    if (notification[0] && timer_ticks() > notification_until) {
        notification[0] = '\0';
        wm_expose_rect(padded(notification_rect));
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
