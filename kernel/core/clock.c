/* Glue between the portable filesystem code and the architecture timer. */

#include <arch/platform.h>
#include <ciel/fs/vfs.h>

uint32_t fs_clock_ms(void)
{
    return (uint32_t)timer_ticks();
}

uint32_t fs_session_date(uint32_t modified_ms)
{
    /* Sample the RTC once per second, not once per directory entry. */
    static rtc_time_t now;
    static uint32_t sampled;
    uint32_t ticks = fs_clock_ms();
    if (!sampled || ticks - sampled >= 1000) {
        rtc_read(&now);
        sampled = ticks;
    }
    if (!now.valid || ticks < modified_ms)
        return 0;
    uint32_t age = (sampled >= modified_ms ? sampled - modified_ms : 0) / 1000;
    uint32_t today = now.hour * 3600 + now.minute * 60 + now.second;
    unsigned year = now.year, month = now.month, day = now.day;
    while (age > today) {
        today += 86400;
        if (--day)
            continue;
        if (!--month) {
            month = 12;
            year--;
        }
        day = 31;
        while (day && !fs_calendar_date(year, month, day))
            day--;
    }
    return fs_calendar_date(year, month, day);
}
