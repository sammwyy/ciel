#pragma once
#include <errno.h>
#include <ciel/desktop.h>
#include <ciel/session.h>
#include <ciel/syscall.h>
#include <ciel/tls.h>
#include "../libciel/arch/x86/invoke.h"

int __result(int result) __attribute__((visibility("hidden")));

static inline uintptr_t *__tcb(void)
{
    uintptr_t *tcb;
    __asm__("movl %%gs:0, %0" : "=r"(tcb));
    return tcb;
}
