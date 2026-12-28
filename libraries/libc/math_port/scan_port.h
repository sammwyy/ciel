#pragma once

typedef struct {
    const char *start, *cursor;
} scan_t;

long double __floatscan(scan_t *f, int precision, int partial) __attribute__((visibility("hidden")));
#define shgetc(f) ((unsigned char)*(f)->cursor++)
#define shunget(f) ((f)->cursor--)
#define shlim(f, n) ((f)->cursor = (f)->start)

/* Keep extended precision during conversion without a libc -> libm dependency. */
static inline long double scale_x87(long double x, int exp)
{
    __asm__("fscale" : "+t"(x) : "u"((long double)exp));
    return x;
}

static inline long double remainder_x87(long double x, long double y)
{
    unsigned short status;
    do {
        __asm__("fprem; fnstsw %%ax" : "+t"(x), "=a"(status) : "u"(y));
    } while (status & 0x400);
    return x;
}

#define scalbn scale_x87
#define scalbnl scale_x87
#define fmodl remainder_x87
#define fabsl __builtin_fabsl
#define copysignl __builtin_copysignl
