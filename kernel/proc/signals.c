#include "internal.h"
#include <ciel/mm/heap.h>
#include <uapi/ciel/signal.h>

typedef struct signal_state {
    ciel_sigaction_t action[CIEL_SIGNAL_COUNT];
    unsigned pending, saved_mask;
    uintptr_t active;
    regs_t saved;
    void *fpu;
    bool returning;
} signal_state_t;

static bool supported(unsigned sig)
{
    return sig == CIEL_SIGKILL || (sig < CIEL_SIGNAL_COUNT && (CIEL_SIGNAL_MASK & (1u << sig)));
}

static bool ignored(unsigned sig, unsigned handler)
{
    return handler == CIEL_SIGNAL_IGNORE || (!handler && sig == CIEL_SIGWINCH);
}

void proc_signals_free(process_t *p)
{
    if (p->signals) {
        kfree(p->signals->fpu);
        kfree(p->signals);
        p->signals = NULL;
    }
}

static bool ensure_state(process_t *p)
{
    if (!p->signals)
        p->signals = kcalloc(1, sizeof(*p->signals));
    return p->signals != NULL;
}

static int install(process_t *p, unsigned sig, const ciel_sigaction_t *action, ciel_sigaction_t *old)
{
    if (!supported(sig) || (action && sig == CIEL_SIGKILL))
        return CIEL_ERR_INVALID;
    if (action && (action->flags & ~(CIEL_SA_RESET | CIEL_SA_RESTART)))
        return CIEL_ERR_UNSUPPORTED;
    if (action && action->handler > CIEL_SIGNAL_IGNORE &&
        (action->handler < USER_BASE || action->handler >= USER_MAP_END ||
         action->entry < USER_BASE || action->entry >= USER_MAP_END))
        return CIEL_ERR_INVALID;
    if (action && !ensure_state(p))
        return CIEL_ERR_NO_MEMORY;
    signal_state_t *s = p->signals;
    if (old)
        *old = s ? s->action[sig] : (ciel_sigaction_t){0};
    if (!action)
        return 0;
    s->action[sig] = *action;
    s->action[sig].mask &= CIEL_SIGNAL_MASK;
    if (ignored(sig, action->handler)) {
        s->pending &= ~(1u << sig);
        proc_threads_discard(p, 1u << sig);
    }
    return 0;
}

unsigned proc_signal_next(process_t *p, const thread_signals_t *thread)
{
    signal_state_t *s = p->signals;
    if (!s || s->active)
        return 0;
    unsigned pending = thread->raised & ~thread->mask;
    if (!pending)
        pending = s->pending & ~thread->mask;
    return pending ? __builtin_ctz(pending) : 0;
}

bool proc_signal_restart(process_t *p, unsigned sig)
{
    return p->signals->action[sig].flags & CIEL_SA_RESTART;
}

void proc_notify(process_t *p, unsigned sig)
{
    signal_state_t *s = p->signals;
    unsigned handler = s ? s->action[sig].handler : 0;
    if (ignored(sig, handler))
        return;
    if (!handler && (!s || sig == CIEL_SIGKILL ||
        (!p->threads && !(p->main_signals.mask & (1u << sig))))) {
        if (p == proc_current)
            arch_leave_user(128 + sig);
        proc_terminate(p, 128 + sig);
        return;
    }
    s->pending |= 1u << sig;
    /* A group chooses the eligible thread at dispatch, not at arrival. */
    if (p->threads || p->state != PROCESS_BLOCKED)
        return;
    unsigned next = proc_signal_next(p, &p->main_signals);
    if (!next)
        return;
    bool restart = proc_signal_restart(p, next);
    if (p->blocked_io) {
        p->blocked_io = NULL;
        if (!restart)
            p->frame.eip += 2;
    } else if (p->wait_set) {
        kfree(p->wait_set);
        p->wait_set = NULL;
        restart = false;
    } else if (p->waiting_pid) {
        p->waiting_pid = p->waiting_status_address = 0;
        if (restart)
            p->frame.eip -= 2;
    } else {
        /* Legacy transactions retain their completion buffer until done. */
        return;
    }
    if (!restart)
        p->frame.eax = CIEL_ERR_INTERRUPTED;
    p->state = PROCESS_READY;
}

static int resume_after_delivery(process_t *p, regs_t *frame, unsigned result)
{
    if (!proc_signal_next(p, proc_thread_signals(p)))
        return result;
    p->frame = *frame;
    p->frame.eax = result;
    p->state = PROCESS_READY;
    arch_leave_user(0);
}

static int set_mask(process_t *p, regs_t *frame)
{
    thread_signals_t *thread = proc_thread_signals(p);
    unsigned old = thread->mask, mask = frame->ecx & CIEL_SIGNAL_MASK;
    switch (frame->ebx) {
    case CIEL_SIG_QUERY: return old;
    case CIEL_SIG_PENDING: return (thread->raised | (p->signals ? p->signals->pending : 0)) & old;
    case CIEL_SIG_BLOCK: mask |= old; break;
    case CIEL_SIG_UNBLOCK: mask = old & ~mask; break;
    case CIEL_SIG_SET: break;
    default: return CIEL_ERR_INVALID;
    }
    if (mask && !ensure_state(p))
        return CIEL_ERR_NO_MEMORY;
    thread->mask = mask;
    return resume_after_delivery(p, frame, old);
}

int process_signal_call(regs_t *frame)
{
    process_t *p = proc_current;
    signal_state_t *s = p->signals;
    if (frame->eax == CIEL_SYS_SIGNAL) {
        ciel_sigaction_t action = {.handler = frame->ecx, .entry = frame->edx}, old;
        int rc = install(p, frame->ebx, &action, &old);
        return rc ? rc : (int)old.handler;
    }
    if (frame->eax == CIEL_SYS_SIGACTION) {
        ciel_sigaction_t action;
        if ((frame->ecx && !process_user_buffer(frame->ecx, sizeof(action), false)) ||
            (frame->edx && !process_user_buffer(frame->edx, sizeof(action), true)))
            return CIEL_ERR_INVALID;
        if (frame->ecx)
            memcpy(&action, (void *)frame->ecx, sizeof(action));
        return install(p, frame->ebx, frame->ecx ? &action : NULL, (void *)frame->edx);
    }
    if (frame->eax == CIEL_SYS_SIGMASK)
        return set_mask(p, frame);
    if (frame->eax == CIEL_SYS_RAISE) {
        unsigned sig = frame->ebx;
        if (!supported(sig))
            return CIEL_ERR_INVALID;
        unsigned handler = s ? s->action[sig].handler : 0;
        if (ignored(sig, handler))
            return 0;
        thread_signals_t *thread = proc_thread_signals(p);
        if (!handler && !(thread->mask & (1u << sig)))
            arch_leave_user(128 + sig);
        thread->raised |= 1u << sig;
        return resume_after_delivery(p, frame, 0);
    }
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
    proc_notify(target, sig);
    return p == target ? resume_after_delivery(p, frame, 0) : 0;
}

/* Keep the interrupted frame in kernel memory. The user trampoline receives
 * only a signal number and a user function; no selectors or flags come back. */
int proc_signal_enter(process_t *p)
{
    signal_state_t *s = p->signals;
    thread_signals_t *thread = proc_thread_signals(p);
    unsigned sig = proc_signal_next(p, thread);
    if (!sig)
        return 0;
    if (thread->raised & (1u << sig))
        thread->raised &= ~(1u << sig);
    else
        s->pending &= ~(1u << sig);
    uintptr_t handler = s->action[sig].handler;
    if (ignored(sig, handler))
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
    proc_read_timer(p)->deadline = 0;
    s->fpu = p->fpu;
    p->fpu = NULL;
    s->active = proc_thread_tls(p);
    s->saved_mask = thread->mask;
    thread->mask |= s->action[sig].mask | (1u << sig);
    p->frame.useresp = sp;
    p->frame.eip = s->action[sig].entry;
    if (s->action[sig].flags & CIEL_SA_RESET)
        s->action[sig] = (ciel_sigaction_t){0};
    p->frame.eflags = 0x202;
    return 0;
}

void proc_signal_thread_exit(process_t *p)
{
    signal_state_t *s = p->signals;
    if (s && s->active == proc_thread_tls(p)) {
        kfree(s->fpu);
        s->fpu = NULL;
        s->active = 0;
    }
}

void proc_signal_restore(process_t *p)
{
    signal_state_t *s = p->signals;
    if (s && s->returning) {
        kfree(p->fpu);
        p->fpu = s->fpu;
        p->frame = s->saved;
        proc_thread_signals(p)->mask = s->saved_mask;
        s->fpu = NULL;
        s->active = 0;
        s->returning = false;
    }
}
