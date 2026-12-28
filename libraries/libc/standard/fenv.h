#pragma once

/* Ciel's i586 ABI uses the thread's x87 environment, not MXCSR. */
#define FE_TONEAREST 0
#define FE_DOWNWARD 0x400
#define FE_UPWARD 0x800
#define FE_TOWARDZERO 0xc00

static inline int fegetround(void)
{
    unsigned short control;
    __asm__ volatile("fnstcw %0" : "=m"(control));
    return control & 0xc00;
}

static inline int fesetround(int mode)
{
    if (mode & ~0xc00)
        return -1;
    unsigned short control;
    __asm__ volatile("fnstcw %0" : "=m"(control));
    control = (control & ~0xc00) | mode;
    __asm__ volatile("fldcw %0" : : "m"(control));
    return 0;
}
