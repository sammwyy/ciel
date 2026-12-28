#pragma once
#include <sys/types.h>

typedef int clockid_t;
typedef int64_t clock_t;
#define CLOCKS_PER_SEC 1000
struct tm {
    int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year;
    int tm_wday, tm_yday, tm_isdst;
};
#define CLOCK_REALTIME 0
#define CLOCK_MONOTONIC 1
struct timespec {
    time_t tv_sec;
    long tv_nsec;
};

#ifdef __cplusplus
extern "C" {
#endif
time_t time(time_t *out);
clock_t clock(void);
double difftime(time_t end, time_t start);
struct tm *gmtime(const time_t *time);
struct tm *localtime(const time_t *time);
struct tm *gmtime_r(const time_t *time, struct tm *out);
struct tm *localtime_r(const time_t *time, struct tm *out);
time_t mktime(struct tm *date);
size_t strftime(char *buf, size_t max, const char *format, const struct tm *date);
int clock_gettime(clockid_t clock, struct timespec *out);
int nanosleep(const struct timespec *duration, struct timespec *remaining);
#ifdef __cplusplus
}
#endif
