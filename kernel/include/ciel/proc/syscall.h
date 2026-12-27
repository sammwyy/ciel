#ifndef CIEL_SYSCALL_H
#define CIEL_SYSCALL_H

#include <arch/platform.h>

void syscall_dispatch(regs_t *frame);

#endif /* CIEL_SYSCALL_H */
