#ifndef CIEL_R3_KERNEL_H
#define CIEL_R3_KERNEL_H

#include <ciel/types.h>
#include <stdarg.h>

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define MIN(a, b)     ((a) < (b) ? (a) : (b))
#define MAX(a, b)     ((a) > (b) ? (a) : (b))
#define CLAMP(v, lo, hi) ((v) < (lo) ? (lo) : ((v) > (hi) ? (hi) : (v)))
#define UNUSED(x)     ((void)(x))
#define NORETURN      __attribute__((noreturn))
#define PACKED        __attribute__((packed))

void klog(const char *fmt, ...);

#endif
