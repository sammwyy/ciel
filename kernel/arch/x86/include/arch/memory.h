#ifndef CIEL_X86_MEMORY_H
#define CIEL_X86_MEMORY_H

#include <ciel/types.h>

extern bool arch_erms;

/* The boot and trap stubs clear DF. Unlike vector operations, these
 * remain available inside syscalls with lazy user FPU state. */
static inline bool arch_bulk_copy(void *dst, const void *src, size_t n)
{
    if (n < 128 || !arch_erms)
        return false;
    __asm__ volatile("rep movsb" : "+D"(dst), "+S"(src), "+c"(n) :: "memory");
    return true;
}

static inline bool arch_bulk_set(void *dst, int value, size_t n)
{
    if (n < 128 || !arch_erms)
        return false;
    __asm__ volatile("rep stosb" : "+D"(dst), "+c"(n) : "a"(value) : "memory");
    return true;
}

#endif
