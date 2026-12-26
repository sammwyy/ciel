#ifndef CIEL_X86_INVOKE_H
#define CIEL_X86_INVOKE_H

static inline int invoke(unsigned number, unsigned a, unsigned b, unsigned c)
{
    int result;
    __asm__ volatile("int $0x80" : "=a"(result)
                     : "a"(number), "b"(a), "c"(b), "d"(c) : "memory");
    return result;
}

#endif
