#pragma once
#include <sys/types.h>

typedef int clockid_t;
#define CLOCK_REALTIME 0
#define CLOCK_MONOTONIC 1
struct timespec {
    time_t tv_sec;
    long tv_nsec;
};

time_t time(time_t *out);
int clock_gettime(clockid_t clock, struct timespec *out);
int nanosleep(const struct timespec *duration, struct timespec *remaining);
