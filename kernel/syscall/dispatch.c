#include "internal.h"
#include <ciel/proc/syscall.h>

/* Some calls suspend the process or return a second result in EDX. */
static void (*const handlers[])(regs_t *) = {
#define SYSCALL(number, handler) [CIEL_SYS_##number] = handler,
#include "handlers.def"
#undef SYSCALL
};

void syscall_dispatch(regs_t *frame)
{
    unsigned number = frame->eax;
    if ((frame->cs & 3) != 3 || !process_active() ||
        number >= ARRAY_SIZE(handlers) || !handlers[number]) {
        frame->eax = CIEL_ERR_NO_SYSCALL;
        return;
    }
    handlers[number](frame);
}
