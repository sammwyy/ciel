#include "internal.h"
#include <ciel/mm/heap.h>

/* Only the BSP enters user mode. Registers and the lazy FPU image belong
 * to the process while dispatched, and to the saved context between turns.
 * Single-threaded programs never allocate a group. */
typedef struct {
    regs_t frame;
    void *fpu;
    wait_set_t *set;
    uintptr_t tls, key, fs_base;
    uint64_t deadline;
    enum thread_wait wait;
    thread_signals_t signals;
    channel_timer_t read_timer;
} context_t;

typedef struct thread_group {
    unsigned current;
    bool saved;
    context_t slots[8];
} group_t;

static group_t *group(process_t *p)
{
    if (!p->threads) {
        p->threads = kcalloc(1, sizeof(group_t));
        if (p->threads) {
            p->threads->slots[0].tls = USER_TLS_TOP;
            p->threads->slots[0].signals = p->main_signals;
            p->main_signals.active = NULL;
        }
    }
    return p->threads;
}

unsigned proc_threads_count(const process_t *p)
{
    if (!p->threads)
        return 1;
    unsigned n = 0;
    for (unsigned i = 0; i < ARRAY_SIZE(p->threads->slots); i++) {
        const context_t *c = &p->threads->slots[i];
        n += c->tls && c->wait != THREAD_DONE;
    }
    return n;
}

void proc_threads_free(process_t *p)
{
    group_t *g = p->threads;
    if (!g)
        return;
    for (unsigned i = 0; i < ARRAY_SIZE(g->slots); i++) {
        kfree(g->slots[i].fpu);
        kfree(g->slots[i].set);
        proc_signal_clear(&g->slots[i].signals);
    }
    kfree(g);
    p->threads = NULL;
}

uintptr_t proc_thread_tls(const process_t *p)
{
    return p->threads ? p->threads->slots[p->threads->current].tls : USER_TLS_TOP;
}

channel_timer_t *proc_read_timer(process_t *p)
{
    group_t *g = p->threads;
    return g ? &g->slots[g->current].read_timer : &p->read_timer;
}

thread_signals_t *proc_thread_signals(process_t *p)
{
    group_t *g = p->threads;
    return g ? &g->slots[g->current].signals : &p->main_signals;
}

void proc_threads_discard(process_t *p, unsigned bit)
{
    p->main_signals.raised &= ~bit;
    if (p->threads)
        for (unsigned i = 0; i < ARRAY_SIZE(p->threads->slots); i++)
            p->threads->slots[i].signals.raised &= ~bit;
}

void proc_threads_save(process_t *p)
{
    group_t *g = p->threads;
    if (!g || p->state != PROCESS_READY || p->code.pending)
        return;
    context_t *c = &g->slots[g->current];
    c->frame = p->frame;
    c->fs_base = p->fs_base;
    c->fpu = p->fpu;
    p->fpu = NULL;
    g->saved = true;
}

uint64_t proc_threads_deadline(const process_t *p)
{
    const group_t *g = p->threads;
    uint64_t next = ~(uint64_t)0;
    if (g && g->saved)
        for (unsigned i = 0; i < ARRAY_SIZE(g->slots); i++) {
            const context_t *c = &g->slots[i];
            if (c->wait == THREAD_TIMER || (c->wait == THREAD_WORD && c->deadline))
                next = MIN(next, c->deadline);
            if (c->wait == THREAD_CHANNEL && c->read_timer.deadline)
                next = MIN(next, c->read_timer.deadline);
            if (c->set)
                next = MIN(next, c->set->changed ? 0 : c->set->deadline);
        }
    return next;
}

static void interrupt_wait(process_t *p, context_t *c)
{
    unsigned sig = proc_signal_next(p, &c->signals);
    if (!sig)
        return;
    if (c->wait == THREAD_SET) {
        kfree(c->set);
        c->set = NULL;
    }
    bool retry = c->wait == THREAD_CHANNEL || c->wait == THREAD_CHILD;
    c->read_timer.deadline = 0;
    if (retry && !proc_signal_restart(p, sig)) {
        c->frame.eip += 2;
        c->frame.eax = CIEL_ERR_INTERRUPTED;
    } else if (c->wait == THREAD_SET || c->wait == THREAD_TIMER)
        c->frame.eax = CIEL_ERR_INTERRUPTED;
    /* Joins and GUI calls retry the trap; word waiters recheck their predicate. */
    c->wait = THREAD_RUN;
}

bool proc_threads_pick(process_t *p)
{
    group_t *g = p->threads;
    if (!g || !g->saved)
        return p->state == PROCESS_READY;
    uint64_t now = timer_ticks();
    for (unsigned i = 0; i < ARRAY_SIZE(g->slots); i++) {
        g->current = (g->current + 1) % ARRAY_SIZE(g->slots);
        context_t *c = &g->slots[g->current];
        if (!c->tls || c->wait == THREAD_DONE)
            continue;
        if (p->signals && c->wait != THREAD_RUN)
            interrupt_wait(p, c);
        if (c->wait == THREAD_TIMER && now >= c->deadline)
            c->wait = THREAD_RUN;
        if (c->wait == THREAD_WORD && c->deadline && now >= c->deadline) {
            c->frame.eax = CIEL_ERR_TIMEOUT;
            c->wait = THREAD_RUN;
        }
        if (c->wait == THREAD_CHANNEL && c->read_timer.deadline && now >= c->read_timer.deadline)
            c->wait = THREAD_RUN;
        if (c->set && proc_wait_result(p, c->set, &c->frame)) {
            p->wait_set = c->set;
            c->set = NULL;
            c->wait = THREAD_RUN;
        }
        if (c->wait != THREAD_RUN)
            continue;
        p->frame = c->frame;
        p->fs_base = c->fs_base;
        p->fpu = c->fpu;
        c->fpu = NULL;
        g->saved = false;
        p->state = PROCESS_READY;
        return true;
    }
    p->state = PROCESS_BLOCKED;
    return false;
}

static unsigned wake(process_t *p, enum thread_wait kind, uintptr_t key, bool one)
{
    group_t *g = p->threads;
    unsigned n = 0;
    if (!g)
        return 0;
    for (unsigned i = 0; i < ARRAY_SIZE(g->slots); i++) {
        context_t *c = &g->slots[i];
        if (c->set && (kind == THREAD_GUI || kind == THREAD_CHANNEL || kind == THREAD_CHILD))
            c->set->changed = true;
        if (c->wait == kind && c->key == key) {
            c->wait = THREAD_RUN;
            n++;
            if (one)
                break;
        }
    }
    if (n && g->saved && p->state == PROCESS_BLOCKED)
        p->state = PROCESS_READY;
    return n;
}

void proc_thread_wake(process_t *p, enum thread_wait kind, uintptr_t key)
{
    wake(p, kind, key, false);
}

static NORETURN void park(regs_t *frame, enum thread_wait kind, uintptr_t key, bool retry)
{
    process_t *p = proc_current;
    group_t *g = p->threads;
    context_t *c = &g->slots[g->current];
    c->wait = kind;
    c->key = key;
    p->frame = *frame;
    if (retry)
        p->frame.eip -= 2; /* Revalidate every pointer on int $0x80 re-entry. */
    else
        p->frame.eax = 0;
    p->state = PROCESS_READY;
    arch_leave_user(0);
}

NORETURN void proc_thread_retry(regs_t *frame, enum thread_wait kind, uintptr_t key)
{
    park(frame, kind, key, true);
}

NORETURN void proc_thread_sleep(regs_t *frame, unsigned ms)
{
    group_t *g = proc_current->threads;
    g->slots[g->current].deadline = timer_ticks() + ms;
    park(frame, THREAD_TIMER, 0, false);
}

NORETURN void proc_thread_wait_set(regs_t *frame, wait_set_t *set)
{
    group_t *g = proc_current->threads;
    g->slots[g->current].set = set;
    park(frame, THREAD_SET, 0, false);
}

static int create(process_t *p, regs_t *frame)
{
    uintptr_t entry = frame->ebx, sp = frame->ecx, tls = frame->edx;
    if (entry < USER_BASE || entry >= USER_MAP_END || tls < USER_MAP_BASE ||
        !process_user_buffer(tls, CIEL_TLS_TCB_BYTES, true) ||
        !process_user_buffer(sp, 8, true))
        return CIEL_ERR_INVALID;
    group_t *g = group(p);
    if (!g)
        return CIEL_ERR_NO_MEMORY;
    context_t *slot = NULL;
    for (unsigned i = 1; i < ARRAY_SIZE(g->slots); i++) {
        if (g->slots[i].tls == tls)
            return CIEL_ERR_BUSY;
        if (!slot && !g->slots[i].tls)
            slot = &g->slots[i];
    }
    if (!slot)
        return CIEL_AGAIN;
    if (!dynlink_worker_tls(p->libraries, tls))
        return CIEL_ERR_IO;
    *slot = (context_t){.tls = tls, .frame = *frame};
    slot->signals.mask = proc_thread_signals(p)->mask;
    slot->frame.eip = entry;
    slot->frame.fs = GDT_USER_FS;
    slot->frame.useresp = sp;
    slot->frame.eflags = 0x202;
    return 0;
}

static int join(process_t *p, regs_t *frame)
{
    group_t *g = p->threads;
    uintptr_t tls = frame->ebx;
    if (!g || !tls || tls == proc_thread_tls(p))
        return CIEL_ERR_INVALID;
    for (unsigned i = 1; i < ARRAY_SIZE(g->slots); i++) {
        context_t *c = &g->slots[i];
        if (c->tls != tls)
            continue;
        if (c->wait != THREAD_DONE)
            proc_thread_retry(frame, THREAD_JOIN, tls);
        if (frame->ecx) {
            if (!process_user_buffer(frame->ecx, sizeof(uintptr_t), true))
                return CIEL_ERR_INVALID;
            *(uintptr_t *)frame->ecx = c->key;
        }
        kfree(c->fpu);
        *c = (context_t){0};
        return 0;
    }
    return CIEL_ERR_NOT_FOUND;
}

int process_thread_call(regs_t *frame)
{
    process_t *p = proc_current;
    switch (frame->eax) {
    case CIEL_SYS_SET_FS_BASE:
        if (frame->ebx && (frame->ebx < USER_BASE || frame->ebx >= USER_MAP_END))
            return CIEL_ERR_INVALID;
        p->fs_base = frame->ebx;
        gdt_set_user_fs(p->fs_base);
        frame->fs = GDT_USER_FS;
        return 0;
    case CIEL_SYS_THREAD_CREATE:
        return create(p, frame);
    case CIEL_SYS_THREAD_JOIN:
        return join(p, frame);
    case CIEL_SYS_THREAD_EXIT:
        if (proc_threads_count(p) == 1)
            arch_leave_user(0);
        proc_signal_clear(proc_thread_signals(p));
        proc_thread_wake(p, THREAD_JOIN, proc_thread_tls(p));
        park(frame, THREAD_DONE, frame->ebx, false);
    case CIEL_SYS_WAIT_WORD:
        if (!group(p))
            return CIEL_ERR_NO_MEMORY;
        if ((frame->ebx & 3) || !process_user_buffer(frame->ebx, 4, false))
            return CIEL_ERR_INVALID;
        if (*(unsigned *)frame->ebx != frame->ecx)
            return CIEL_AGAIN;
        p->threads->slots[p->threads->current].deadline = frame->edx ? timer_ticks() + frame->edx : 0;
        park(frame, THREAD_WORD, frame->ebx, false);
    case CIEL_SYS_WAKE_WORD:
        return wake(p, THREAD_WORD, frame->ebx, frame->ecx == 1);
    case CIEL_SYS_YIELD:
        p->frame = *frame;
        p->frame.eax = 0;
        p->state = PROCESS_READY;
        arch_leave_user(0);
    default:
        return CIEL_ERR_INVALID;
    }
}
