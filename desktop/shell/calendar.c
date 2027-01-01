#include "internal.h"
#include <ciel/lib/printf.h>

/* Sakamoto's day-of-week, 0 = Sunday. */
static int weekday(int y, int m, int d)
{
    static const int t[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if (m < 3)
        y -= 1;
    return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
}

static int days_in_month(int y, int m)
{
    static const int days[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
    return m == 2 && leap ? 29 : days[m - 1];
}

void shell_draw_calendar(rect_t r)
{
    static const char *const months[] = {
        "January", "February", "March", "April", "May", "June", "July",
        "August", "September", "October", "November", "December",
    };
    static const char *const days[] = {
        "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday",
        "Saturday",
    };
    widget_panel(r, COLOR_PANEL, COLOR_BORDER);
    gfx_gradient_v(r.x + 2, r.y + 2, r.w - 4, 40, COLOR_TITLE_ACTIVE,
                   COLOR_ACCENT_DARK);
    widget_icon(r.x + 8, r.y + 6, 32, ICON_CALENDAR);
    rtc_time_t now;
    rtc_read(&now);
    char line[48];
    if (!now.valid || now.month < 1 || now.month > 12) {
        gfx_text_alpha(r.x + 48, r.y + 14, "Clock unavailable", COLOR_ACCENT_TEXT, 220);
        return;
    }
    int wd = weekday(now.year, now.month, now.day);
    gfx_text_bold(r.x + 48, r.y + 5, days[wd], COLOR_ACCENT_TEXT);
    ksnprintf(line, sizeof(line), "%u %s %u", now.day, months[now.month - 1],
              now.year);
    gfx_text_alpha(r.x + 48, r.y + 22, line, COLOR_ACCENT_TEXT, 220);

    int gx = r.x + 12, gy = r.y + 50;
    static const char *const heads[] = { "Su", "Mo", "Tu", "We", "Th", "Fr",
                                         "Sa" };
    for (int i = 0; i < 7; i++) {
        int hw = gfx_text_width(heads[i]);
        gfx_text(gx + i * 28 + (28 - hw) / 2, gy, heads[i],
                 i == 0 || i == 6 ? COLOR_DANGER : COLOR_TEXT_DIM);
    }
    gfx_hline(gx, gy + 18, 7 * 28, COLOR_BORDER);
    int first = weekday(now.year, now.month, 1);
    int count = days_in_month(now.year, now.month);
    for (int d = 1; d <= count; d++) {
        int cell = first + d - 1;
        int cx = gx + (cell % 7) * 28, cy = gy + 22 + (cell / 7) * 20;
        ksnprintf(line, sizeof(line), "%d", d);
        int dw = gfx_text_width(line);
        if (d == now.day) {
            gfx_fill_rect(cx + 2, cy - 1, 24, 18, COLOR_ACCENT_DARK);
            gfx_text_bold(cx + (28 - gfx_text_bold_width(line)) / 2, cy, line, COLOR_ACCENT_TEXT);
        } else {
            gfx_text(cx + (28 - dw) / 2, cy, line, COLOR_TEXT);
        }
    }
    uint32_t s = (uint32_t)(timer_ticks() / 1000);
    ksnprintf(line, sizeof(line), "%02u:%02u:%02u  up %uh %02um", now.hour,
              now.minute, now.second, s / 3600, (s / 60) % 60);
    gfx_text(r.x + 12, r.y + r.h - 20, line, COLOR_TEXT_DIM);
}
