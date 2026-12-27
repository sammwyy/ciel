#include "internal.h"
#include <ciel/tty/tty.h>

void sys_pair(regs_t *frame)
{
    frame->eax = process_user_buffer(frame->ebx, 2 * sizeof(int), true) ?
                 process_pair((int *)frame->ebx, frame->ecx != 0) : -1;
}

void sys_dup(regs_t *frame)
{
    frame->eax = process_dup(frame->ebx, frame->ecx);
}

void sys_tty(regs_t *frame)
{
    frame->eax = process_tty(frame->ebx, frame->ecx, frame->edx);
}

void sys_job(regs_t *frame)
{
    frame->eax = process_job(frame->ebx, frame->ecx);
}

void sys_env(regs_t *frame)
{
    frame->eax = process_environment((char *)frame->ebx, frame->ecx, frame->edx);
}

void sys_session(regs_t *frame)
{
    frame->eax = tty_action(frame->ebx, frame->ecx);
}
