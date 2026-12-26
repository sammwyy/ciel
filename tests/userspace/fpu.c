#include <ciel/syscall.h>

void _start(void)
{
    unsigned initial, after;
    __asm__ volatile("movd %%xmm1,%0; pcmpeqd %%xmm1,%%xmm1; fld1" : "=r"(initial));
    for (volatile unsigned i = 0; i < 5000000; i++)
        ;
    int one;
    __asm__ volatile("movd %%xmm1,%0; fistpl %1" : "=r"(after), "=m"(one));
    int failed = initial || after != ~0u || one != 1;
    __asm__ volatile("int $0x80" : : "a"(CIEL_SYS_EXIT), "b"(failed)
                     : "memory");
    for (;;)
        ;
}
