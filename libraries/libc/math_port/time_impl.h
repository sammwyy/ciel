#pragma once
#include <time.h>

__attribute__((visibility("hidden"))) int __secs_to_tm(long long t, struct tm *tm);
__attribute__((visibility("hidden"))) long long __tm_to_secs(const struct tm *tm);
__attribute__((visibility("hidden"))) int __month_to_secs(int month, int leap);
__attribute__((visibility("hidden"))) long long __year_to_secs(long long year, int *leap);
