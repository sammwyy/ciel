#include <stdio.h>
#include <string.h>
#include <time.h>
#include "internal.h"
#include "math_port/time_impl.h"

clock_t clock(void)
{
    ciel_process_info_t info;
    unsigned pid = getpid();
    for (unsigned i = 0; invoke(CIEL_SYS_PROCLIST, i, (uintptr_t)&info, 0) == 1; i++)
        if (info.pid == pid)
            return info.cpu_ms;
    return -1;
}

double difftime(time_t end, time_t start)
{
    return (long double)end - (long double)start;
}

struct tm *gmtime_r(const time_t *t, struct tm *out)
{
    if (__secs_to_tm(*t, out)) {
        errno = EOVERFLOW;
        return NULL;
    }
    out->tm_isdst = 0;
    return out;
}

struct tm *gmtime(const time_t *t)
{
    static struct tm date;
    return gmtime_r(t, &date);
}

/* Ciel's system clock and local calendar are UTC. */
struct tm *localtime(const time_t *t) { return gmtime(t); }
struct tm *localtime_r(const time_t *t, struct tm *out) { return gmtime_r(t, out); }

time_t mktime(struct tm *date)
{
    time_t t = __tm_to_secs(date);
    return gmtime_r(&t, date) ? t : -1;
}

size_t strftime(char *buf, size_t max, const char *format, const struct tm *t)
{
    static const char *const days[] = {"Sunday", "Monday", "Tuesday", "Wednesday",
                                       "Thursday", "Friday", "Saturday"};
    static const char *const months[] = {"January", "February", "March", "April", "May", "June",
        "July", "August", "September", "October", "November", "December"};
    size_t used = 0;
    while (*format) {
        if (used >= max)
            return 0;
        if (*format != '%') {
            buf[used++] = *format++;
            continue;
        }
        const char *s = NULL, *nested = NULL;
        int value = 0, width = 2;
        char number[24];
        char spec = *++format;
        switch (spec) {
        case 'a': case 'A':
            if ((unsigned)t->tm_wday >= 7) return 0;
            s = days[t->tm_wday]; break;
        case 'h': case 'b': case 'B':
            if ((unsigned)t->tm_mon >= 12) return 0;
            s = months[t->tm_mon]; break;
        case 'Y': snprintf(number, sizeof(number), "%04lld", t->tm_year + 1900LL); s = number; break;
        case 'y': value = (t->tm_year % 100 + 100) % 100; break;
        case 'm': value = t->tm_mon + 1; break;
        case 'd': case 'e': value = t->tm_mday; break;
        case 'H': value = t->tm_hour; break;
        case 'I': value = (t->tm_hour + 11) % 12 + 1; break;
        case 'M': value = t->tm_min; break;
        case 'S': value = t->tm_sec; break;
        case 'w': value = t->tm_wday; width = 1; break;
        case 'u': value = t->tm_wday ? t->tm_wday : 7; width = 1; break;
        case 'j': value = t->tm_yday + 1; width = 3; break;
        case 'p': s = t->tm_hour < 12 ? "AM" : "PM"; break;
        case 'z': s = "+0000"; break;
        case 'Z': s = "UTC"; break;
        case 'c': nested = "%a %b %e %T %Y"; break;
        case 'x': case 'D': nested = "%m/%d/%y"; break;
        case 'X': case 'T': nested = "%H:%M:%S"; break;
        case 'R': nested = "%H:%M"; break;
        case 'r': nested = "%I:%M:%S %p"; break;
        case 'F': nested = "%Y-%m-%d"; break;
        case 'n': s = "\n"; break;
        case 't': s = "\t"; break;
        case '%': s = "%"; break;
        default: return 0;
        }
        format++;
        if (nested) {
            size_t n = strftime(buf + used, max - used, nested, t);
            if (!n)
                return 0;
            used += n;
            continue;
        }
        if (!s) {
            snprintf(number, sizeof(number), spec == 'e' ? "%*d" : "%0*d", width, value);
            s = number;
        }
        size_t n = spec == 'a' || spec == 'b' || spec == 'h' ? 3 : strlen(s);
        if (n >= max - used)
            return 0;
        memcpy(buf + used, s, n);
        used += n;
    }
    if (used >= max)
        return 0;
    buf[used] = 0;
    return used;
}
