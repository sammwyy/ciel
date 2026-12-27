#include <ciel/fs/vfs.h>

static unsigned month_days(unsigned year, unsigned month)
{
    static const uint8_t days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    bool leap = !(year % 4) && (year % 100 || !(year % 400));
    return days[month - 1] + (month == 2 && leap);
}

uint32_t fs_calendar_date(unsigned year, unsigned month, unsigned day)
{
    if (year < 1900 || year > 9999 || !month || month > 12 ||
        !day || day > month_days(year, month))
        return 0;
    return year * 10000 + month * 100 + day;
}

int fs_days_since_epoch(unsigned year, unsigned month, unsigned day)
{
    if (year < 1970 || !fs_calendar_date(year, month, day))
        return -1;
    unsigned days = day - 1;
    for (unsigned y = 1970; y < year; y++)
        days += 337 + month_days(y, 2);
    for (unsigned m = 1; m < month; m++)
        days += month_days(year, m);
    return days;
}

uint32_t fs_date_from_days(unsigned days)
{
    unsigned year = 1970, month = 1;
    while (year <= 9999) {
        unsigned length = 337 + month_days(year, 2);
        if (days < length)
            break;
        days -= length;
        year++;
    }
    if (year > 9999)
        return 0;
    while (days >= month_days(year, month)) {
        days -= month_days(year, month);
        month++;
    }
    return fs_calendar_date(year, month, days + 1);
}
