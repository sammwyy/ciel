#include "internal.h"
#include <ciel/mm/heap.h>
#include <uapi/ciel/signal.h>

typedef struct signal_state {
    struct { uintptr_t handler, entry; } action[CIEL_SIGNAL_COUNT];
    unsigned pending, directed;
    uintptr_t target, active;
    regs_t saved;
    void *fpu;
    bool returning;
} signal_state_t;

static bool supported(unsigned sig)
{
    return sig == CIEL_SIGINT || sig == CIEL_SIGABRT || sig == CIEL_SIGKILL ||
           sig == CIEL_SIGUSR1 || sig == CIEL_SIGUSR2 || sig == CIEL_SIGTERM;
}

void proc_signals_free(process_t *p)
{
    if (p->signals) {
        kfree(p->signals->fpu);
        kfree(p->signals);
        p->signals = NULL;
    }
}

static int install(process_t *p, unsigned sig, uintptr_t handler, uintptr_t entry)
{
    if (!supported(sig) || sig == CIEL_SIGKILL)
        return CIEL_ERR_INVALID;
    if (handler > CIEL_SIGNAL_IGNORE && (handler < USER_BASE || handler >= USER_MAP_END ||
        entry < USER_BASE || entry >= USER_MAP_END))
        return CIEL_ERR_INVALID;
    if (!p->signals) {
        if (!handler)
            return 0;
        p->signals = kcalloc(1, sizeof(*p->signals));
        if (!p->signals)
            return CIEL_ERR_NO_MEMORY;
    }
    signal_state_t *s = p->signals;
    unsigned old = s->action[sig].handler;
    s->action[sig].handler = handler;
    s->action[sig].entry = entry;
    if (handler == CIEL_SIGNAL_IGNORE) {
        s->pending &= ~(1u << sig);
        if (s->directed == sig)
            s->target = s->directed = 0;
    }
    return old;
}

void proc_notify(process_t *p, unsigned sig)
{
    signal_state_t *s = p->signals;
    if (!s || !s->action[sig].handler) {
        if (p == proc_current)
            arch_leave_user(128 + sig);
        proc_terminate(p, 128 + sig);
        return;
    }
    if (s->action[sig].handler == CIEL_SIGNAL_IGNORE)
        return;
    s->pending |= 1u << sig;
    if (s->active || p->state != PROCESS_BLOCKED)
        return;
    if (p->blocked_io) {
        p->blocked_io = NULL;
        p->frame.eip += 2;
    } else if (p->wait_set) {
        kfree(p->wait_set);
        p->wait_set = NULL;
    } else if (p->waiting_pid) {
        p->waiting_pid = p->waiting_status_address = 0;
    } else {
        /* Legacy transactions retain their completion buffer until done. */
        proc_threads_interrupt(p);
        return;
    }
    p->frame.eax = CIEL_ERR_INTERRUPTED;
    p->state = PROCESS_READY;
}

int process_signal_call(regs_t *frame)
{
    process_t *p = proc_current;
    signal_state_t *s = p->signals;
    if (frame->eax == CIEL_SYS_SIGNAL)
        return install(p, frame->ebx, frame->ecx, frame->edx);
    if (frame->eax == CIEL_SYS_SIGNAL_RETURN) {
        if (!s || !s->active || s->active != proc_thread_tls(p))
            return CIEL_ERR_INVALID;
        s->returning = true;
        p->state = PROCESS_READY;
        arch_leave_user(0);
    }
    unsigned sig = frame->ecx;
    if (sig && !supported(sig))
        return CIEL_ERR_INVALID;
    process_t *target = proc_live(frame->ebx);
    if (!target)
        return CIEL_ERR_NOT_FOUND;
    if (target != p && target->parent_pid != p->pid)
        return CIEL_ERR_ACCESS;
    if (!sig)
        return 0;
    if (target == p && s && s->directed && s->action[sig].handler > CIEL_SIGNAL_IGNORE)
        return CIEL_AGAIN;
    proc_notify(target, sig);
    if (p == target && s && !s->active && (s->pending & (1u << sig))) {
        s->target = proc_thread_tls(p);
        s->directed = sig;
        p->frame = *frame;
        p->frame.eax = 0;
        p->state = PROCESS_READY;
        arch_leave_user(0);
    }
    return 0;
}

/* Keep the interrupted frame in kernel memory. The user trampoline receives
 * only a signal number and a user function; no selectors or flags come back. */
int proc_signal_enter(process_t *p)
{
    signal_state_t *s = p->signals;
    if (!s || !s->pending || s->active || (s->target && s->target != proc_thread_tls(p)))
        return 0;
    unsigned sig = s->directed ? s->directed : (unsigned)__builtin_ctz(s->pending);
    s->pending &= ~(1u << sig);
    s->target = s->directed = 0;
    uintptr_t handler = s->action[sig].handler;
    if (handler == CIEL_SIGNAL_IGNORE)
        return 0;
    if (!handler)
        return 128 + sig;
    uintptr_t sp = ALIGN_DOWN(p->frame.useresp - 8u, 16u) - 4u;
    if (!process_user_buffer(sp, 12, true) &&
        (!process_data_fault(sp, sp, true) || !process_user_buffer(sp, 12, true)))
        return 139;
    uint32_t *args = (uint32_t *)sp;
    args[0] = 0;
    args[1] = sig;
    args[2] = handler;
    s->saved = p->frame;
    s->fpu = p->fpu;
    p->fpu = NULL;
    s->active = proc_thread_tls(p);
    p->frame.useresp = sp;
    p->frame.eip = s->action[sig].entry;
    p->frame.eflags = 0x202;
    return 0;
}

void proc_signal_restore(process_t *p)
{
    signal_state_t *s = p->signals;
    if (s && s->returning) {
        kfree(p->fpu);
        p->fpu = s->fpu;
        p->frame = s->saved;
        s->fpu = NULL;
        s->active = 0;
        s->returning = false;
    }
}
