/* Kernel-wide helpers: logging, assertions, panics and small utilities. */
#ifndef CIEL_KERNEL_H
#define CIEL_KERNEL_H

#include <ciel/types.h>
#include <uapi/ciel/version.h>

#define CIEL_NAME    "Ciel"

#define ARRAY_SIZE(a)  (sizeof(a) / sizeof((a)[0]))
#define MIN(a, b)      ((a) < (b) ? (a) : (b))
#define MAX(a, b)      ((a) > (b) ? (a) : (b))
#define CLAMP(v, lo, hi) MAX(lo, MIN(v, hi))
#define ALIGN_UP(v, a)   (((v) + ((a) - 1)) & ~((a) - 1))
#define ALIGN_DOWN(v, a) ((v) & ~((a) - 1))

#define PACKED     __attribute__((packed))
#define NORETURN   __attribute__((noreturn))
#define PRINTFLIKE(f, a) __attribute__((format(printf, f, a)))
#define UNUSED(x)  ((void)(x))

/* Kernel log: always written to the COM1 serial port, and mirrored to the
 * text-mode console while the machine is still in text mode. */
void klog(const char *fmt, ...) PRINTFLIKE(1, 2);

/* Unrecoverable error: paints a diagnostic screen and halts the CPU. */
NORETURN void panic(const char *fmt, ...) PRINTFLIKE(1, 2);

#define KASSERT(cond)                                                     \
    do {                                                                  \
        if (!(cond))                                                      \
            panic("assertion failed: %s (%s:%d)", #cond, __FILE__,        \
                  __LINE__);                                              \
    } while (0)

#endif /* CIEL_KERNEL_H */
