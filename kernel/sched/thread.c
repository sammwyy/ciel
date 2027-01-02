/* Kernel threads: private stacks. The boot processor's PIT drives real,
 * timer-interrupt preemption (thread_preempt() below); SMP application
 * processors have no local timer armed and instead run threads
 * cooperatively, back to back, via thread_run() - see smp.c:ap_entry().
 *
 * The thread pool (threads[]) and every field two cores could touch at
 * once are protected by pool_lock, a real spinlock - irq_save()/
 * irq_restore() alone only ever stopped *this* core's own interrupts, so
 * once a second core can be running thread_run()/thread_preempt() at the
 * same time it is not enough. "current" and "the context to return to
 * when a thread yields" are inherently per-core, so they are arrays
 * indexed by local APIC ID rather than single globals; the one exception,
 * the cooperative-resume context prepare_cooperative_frame() hands to
 * arch_resume_context() (context.S), travels in the synthetic frame's own
 * %eax slot instead, precisely so two cores resuming at once never share
 * a global to race on.
 */

#include <arch/platform.h>
#include <ciel/mm/heap.h>
#include <arch/io.h>
#include <ciel/kernel.h>
#include <arch/lapic.h>
#include <ciel/sched/parallel.h>
#include <ciel/proc/process.h>
#include <ciel/sched/smp.h>
#include <ciel/sched/spinlock.h>
#include <ciel/lib/string.h>
#include <ciel/sched/thread.h>

#define SMP_MAX_CPUS 32 /* matches ACPI_MAX_CPUS (ciel/acpi.h) */

typedef struct {
    uint32_t ebx, esi, edi, ebp, esp, eip;
} thread_context_t;

struct kernel_thread {
    thread_context_t context;
    uint8_t *stack;
    thread_entry_fn entry;
    void *arg;
    uint64_t wake_at;
    regs_t irq_frame;
    regs_t *irq_frame_ptr;
    bool irq_frame_valid;
    uint32_t id;
    thread_state_t state;
    /* The state (and, for THREAD_BLOCKED, the queue) a yield/sleep/block/
     * exit wants once it is actually safe to publish - see the big
     * comment on switch_to_scheduler() for why this can't just be
     * `state` itself. */
    thread_state_t pending_state;
    thread_wait_queue_t *pending_queue;
    bool used;
    bool started;
    bool detached;
    bool cancel_requested;
    bool bsp_only; /* see thread_spawn_pinned() */
    int exit_status;
    kernel_thread_t *joiner;
    thread_wait_queue_t joiners;
    kernel_thread_t *wait_next;
    thread_wait_queue_t *waiting_on;
    char name[24];
    void *fpu;
};

extern void arch_context_switch(thread_context_t *from,
                                const thread_context_t *to);
extern void arch_resume_irq(void);
extern void arch_resume_context(void);


static kernel_thread_t threads[THREAD_MAX];
static spinlock_t      pool_lock;
static uint32_t        next_id;
/* Set once the boot processor starts running threads; every core's
 * thread_preempt() then reads it as a simple "is the scheduler live yet"
 * gate, so it is intentionally a single shared flag, not per-core. */
static bool            preemption_enabled;
static size_t          scheduler_cursor;
static uint32_t        idle_aps;
static uint32_t        thread_switches;

/* Per-CPU scheduling state, indexed by local APIC ID. QEMU (and every
 * machine this targets) hands out small, dense, 0-based APIC IDs, so no
 * separate lookup table is needed. */
static kernel_thread_t  *current_by_cpu[SMP_MAX_CPUS];
static thread_context_t  scheduler_context_by_cpu[SMP_MAX_CPUS];

static inline size_t cpu_index(void)
{
    uint32_t id = lapic_id();
    return id < SMP_MAX_CPUS ? id : 0;
}

#define current             (current_by_cpu[cpu_index()])
#define scheduler_context    (scheduler_context_by_cpu[cpu_index()])

static void context_return(void)
{
    kernel_thread_t *thread = current;
    thread->entry(thread->arg);
    thread_exit();
}

static void copy_name(char *dst, const char *src)
{
    size_t i = 0;
    if (!src)
        src = "thread";
    for (; i + 1 < 24 && src[i]; i++)
        dst[i] = src[i];
    dst[i] = '\0';
}

void thread_init(void)
{
    /* Every core's slot is reset here, up front, on the boot processor -
     * this must not itself depend on cpu_index()/lapic_id(), since it
     * runs before smp_init() has brought up even this core's own local
     * APIC. */
    memset(threads, 0, sizeof(threads));
    memset(current_by_cpu, 0, sizeof(current_by_cpu));
    memset(scheduler_context_by_cpu, 0, sizeof(scheduler_context_by_cpu));
    spin_init(&pool_lock);
    next_id = 1;
    preemption_enabled = false;
    scheduler_cursor = 0;
}

static void thread_bootstrap(void)
{
    /* A fresh worker has no saved interrupt state. Its stack is live now. */
    sti();
    context_return();
}

void thread_wait_queue_init(thread_wait_queue_t *queue)
{
    queue->head = NULL;
    queue->tail = NULL;
}

/* Callers must hold pool_lock. */
static void wait_remove_locked(kernel_thread_t *thread)
{
    thread_wait_queue_t *queue = thread->waiting_on;
    if (!queue)
        return;
    kernel_thread_t *prev = NULL;
    for (kernel_thread_t *it = queue->head; it; it = it->wait_next) {
        if (it != thread) {
            prev = it;
            continue;
        }
        if (prev)
            prev->wait_next = it->wait_next;
        else
            queue->head = it->wait_next;
        if (queue->tail == it)
            queue->tail = prev;
        it->wait_next = NULL;
        it->waiting_on = NULL;
        return;
    }
    thread->waiting_on = NULL;
    thread->wait_next = NULL;
}

/* Never call with pool_lock held: a thread giving up its own core must not
 * carry a lock across the switch, or nothing could ever release it.
 *
 * Also never publish a state here that makes this thread claimable by
 * another core (READY/BLOCKED/SLEEPING/DEAD) before this call returns:
 * arch_context_switch() only finishes overwriting %esp partway through
 * its own body, so for a few instructions this thread is still genuinely
 * executing on its own stack even though `thread->context` already looks
 * complete. A second core that claimed it in that window - because
 * thread_yield()/sleep()/block()/thread_exit_code() had already set
 * `state` to something claimable - would resume the very same stack this
 * core is still standing on. Every caller below instead records the
 * *intended* state in `pending_state` and lets thread_run() commit it to
 * `state`, under pool_lock, only once this call has actually returned -
 * which is the one moment both cores agree the handoff is done. */
static void switch_to_scheduler(void)
{
    /* Keep the PIT out until thread_run() has cleared current on the
     * scheduler stack. A tick in that gap would save the scheduler's
     * interrupt frame as this worker's resume point. */
    bool enabled = irq_save();
    kernel_thread_t *thread = current;
    thread->irq_frame_valid = false;
    __atomic_fetch_add(&thread_switches, 1, __ATOMIC_RELAXED);
    arch_fpu_save(thread->fpu);
    arch_context_switch(&thread->context, &scheduler_context);
    arch_fpu_restore(thread->fpu);
    irq_restore(enabled);
}

/* Called with pool_lock held. One newly runnable worker needs at most
 * one idle core, and pinned workers must never wake an AP. */
static void notify_worker(const kernel_thread_t *thread)
{
    if (thread->bsp_only || !idle_aps)
        return;
    unsigned id = __builtin_ctz(idle_aps);
    idle_aps &= ~(1u << id);
    lapic_wake(id);
}

typedef struct {
    parallel_fn fn;
    const void *context;
    unsigned count, next, active;
    uint32_t invited;
} batch_t;

static batch_t *batch; /* Protected by pool_lock, including late wakeups. */
static uint32_t ap_jobs;
static uint32_t ap_idle_ticks[SMP_MAX_CPUS];
static uint32_t ap_idle_since[SMP_MAX_CPUS];

uint32_t thread_ap_jobs(void)
{
    return __atomic_load_n(&ap_jobs, __ATOMIC_RELAXED) + process_ap_runs();
}

uint32_t thread_context_switches(void)
{
    return __atomic_load_n(&thread_switches, __ATOMIC_RELAXED);
}

uint32_t thread_ap_idle_ticks(uint32_t apic_id)
{
    if (apic_id >= SMP_MAX_CPUS)
        return 0;
    bool saved = spin_lock_irqsave(&pool_lock);
    uint32_t total = ap_idle_ticks[apic_id];
    if (idle_aps & (1u << apic_id)) {
        uint32_t now = (uint32_t)timer_ticks();
        total += now - ap_idle_since[apic_id];
    }
    spin_unlock_irqrestore(&pool_lock, saved);
    return total;
}

static unsigned drain(batch_t *work)
{
    unsigned done = 0;
    for (;;) {
        unsigned i = __atomic_fetch_add(&work->next, 1, __ATOMIC_RELAXED);
        if (i >= work->count)
            return done;
        work->fn(work->context, i);
        done++;
    }
}

void parallel_for(unsigned count, unsigned helpers, parallel_fn fn, const void *context)
{
    batch_t work = {.fn = fn, .context = context, .count = count};
    if (count > 1 && helpers) {
        bool saved = spin_lock_irqsave(&pool_lock);
        if (!batch) {
            helpers = MIN(helpers, count - 1);
            while (idle_aps && helpers) {
                helpers--;
                unsigned id = __builtin_ctz(idle_aps);
                idle_aps &= ~(1u << id);
                work.invited |= 1u << id;
                lapic_wake(id);
            }
            if (work.invited)
                batch = &work;
        }
        spin_unlock_irqrestore(&pool_lock, saved);
    }
    if (!work.invited) {
        for (unsigned i = 0; i < count; i++)
            fn(context, i);
        return;
    }
    drain(&work);
    /* Retract unclaimed invitations before waiting. A descheduled vCPU
     * that never started must not hold up the frame or borrow stale data. */
    bool saved = spin_lock_irqsave(&pool_lock);
    batch = NULL;
    spin_unlock_irqrestore(&pool_lock, saved);
    while (__atomic_load_n(&work.active, __ATOMIC_ACQUIRE))
        __asm__ volatile("pause");
}

bool thread_wake_idle_ap(uint32_t preferred_apic)
{
    if (smp_cpu_count() <= 1 || !__atomic_load_n(&idle_aps, __ATOMIC_RELAXED))
        return false;
    bool saved = spin_lock_irqsave(&pool_lock);
    uint32_t mask = idle_aps;
    if (!mask) {
        spin_unlock_irqrestore(&pool_lock, saved);
        return false;
    }
    unsigned id = (preferred_apic < SMP_MAX_CPUS && (mask & (1u << preferred_apic)))
                  ? preferred_apic : (unsigned)__builtin_ctz(mask);
    idle_aps &= ~(1u << id);
    spin_unlock_irqrestore(&pool_lock, saved);
    lapic_wake(id);
    return true;
}

void thread_idle_ap(void)
{
    size_t idx = cpu_index();
    uint32_t bit = 1u << idx;
    bool saved = spin_lock_irqsave(&pool_lock);
    for (size_t i = 0; i < ARRAY_SIZE(threads); i++)
        if (threads[i].used && !threads[i].bsp_only && threads[i].state == THREAD_READY) {
            spin_unlock_irqrestore(&pool_lock, saved);
            return;
        }
    if (process_ap_has_work()) {
        spin_unlock_irqrestore(&pool_lock, saved);
        return;
    }
    /* Keep interrupts masked from registration until STI;HLT, so a wake
     * racing the unlock remains pending rather than arriving too early. */
    uint32_t start = (uint32_t)timer_ticks();
    ap_idle_since[idx] = start;
    idle_aps |= bit;
    spin_unlock_irqrestore(&pool_lock, false);
    arch_idle();
    saved = spin_lock_irqsave(&pool_lock);
    ap_idle_ticks[idx] += (uint32_t)timer_ticks() - start;
    idle_aps &= ~bit;
    if (batch && (batch->invited & bit)) {
        batch_t *work = batch;
        __atomic_fetch_add(&work->active, 1, __ATOMIC_RELAXED);
        spin_unlock_irqrestore(&pool_lock, saved);
        unsigned done = drain(work);
        __atomic_fetch_add(&ap_jobs, done, __ATOMIC_RELAXED);
        __atomic_fetch_sub(&work->active, 1, __ATOMIC_RELEASE);
        return;
    }
    spin_unlock_irqrestore(&pool_lock, saved);
}

static kernel_thread_t *thread_spawn_internal(const char *name,
                                              thread_entry_fn entry,
                                              void *arg, bool bsp_only)
{
    if (!entry)
        return NULL;

    /* Allocate only the selected format, only for live threads. The stack
     * grows down from its original top, below the aligned register image. */
    size_t bytes = arch_fpu_size();
    uint8_t *stack = kmalloc(THREAD_STACK_SIZE + bytes + FPU_ALIGNMENT - 1);
    if (!stack)
        return NULL;
    void *fpu = (void *)ALIGN_UP((uintptr_t)stack + THREAD_STACK_SIZE, FPU_ALIGNMENT);
    memset(fpu, 0, bytes);

    bool saved = spin_lock_irqsave(&pool_lock);
    for (size_t i = 0; i < ARRAY_SIZE(threads); i++) {
        kernel_thread_t *thread = &threads[i];
        if (thread->used)
            continue;

        memset(thread, 0, sizeof(*thread));
        thread->stack = stack;
        thread->fpu = fpu;
        thread->entry = entry;
        thread->arg = arg;
        thread->bsp_only = bsp_only;
        thread->id = next_id++;
        if (next_id == 0)
            next_id = 1;
        thread->state = THREAD_READY;
        thread->used = true;
        thread->started = false;
        thread->detached = false;
        thread->irq_frame.ds = GDT_KERNEL_DATA;
        thread->irq_frame.fs = GDT_KERNEL_DATA;
        thread->irq_frame.int_no = 32;
        thread->irq_frame.err_code = 0;
        thread->irq_frame.eip = (uint32_t)(uintptr_t)thread_bootstrap;
        thread->irq_frame.cs = GDT_KERNEL_CODE;
        thread->irq_frame.eflags = 0x202;
        thread->irq_frame.useresp = 0;
        thread->irq_frame.ss = GDT_KERNEL_DATA;
        thread->irq_frame_ptr = &thread->irq_frame;
        thread->irq_frame_valid = true;
        thread_wait_queue_init(&thread->joiners);
        copy_name(thread->name, name);

        uintptr_t top = (uintptr_t)stack + THREAD_STACK_SIZE;
        top &= ~(uintptr_t)0x0F;
        thread->context.esp = (uint32_t)top;
        thread->context.eip = (uint32_t)(uintptr_t)thread_bootstrap;
        notify_worker(thread);
        spin_unlock_irqrestore(&pool_lock, saved);
        return thread;
    }
    spin_unlock_irqrestore(&pool_lock, saved);
    kfree(stack);
    return NULL;
}

kernel_thread_t *thread_spawn(const char *name, thread_entry_fn entry,
                              void *arg)
{
    return thread_spawn_internal(name, entry, arg, false);
}

kernel_thread_t *thread_spawn_pinned(const char *name, thread_entry_fn entry,
                                     void *arg)
{
    return thread_spawn_internal(name, entry, arg, true);
}

void thread_yield(void)
{
    if (!current)
        return;
    current->pending_state = THREAD_READY;
    switch_to_scheduler();
}

void thread_sleep(uint32_t milliseconds)
{
    if (!current)
        return;
    current->wake_at = timer_ticks() + milliseconds;
    current->pending_state = THREAD_SLEEPING;
    switch_to_scheduler();
}

void thread_block(void)
{
    if (!current)
        return;
    current->pending_state = THREAD_BLOCKED;
    switch_to_scheduler();
}

void thread_block_on(thread_wait_queue_t *queue)
{
    if (!current)
        return;
    /* Linking into `queue` is deferred to thread_run(), alongside
     * `pending_state`, for the same reason - see switch_to_scheduler().
     * Linking it here instead would let a waker on another core find it
     * in the queue and unlink it again (thread_wake_one() does that
     * unconditionally) before `state` ever actually became BLOCKED, so
     * the wakeup would be silently lost. */
    current->pending_state = THREAD_BLOCKED;
    current->pending_queue = queue;
    switch_to_scheduler();
}

void thread_wake_one(thread_wait_queue_t *queue)
{
    bool saved = spin_lock_irqsave(&pool_lock);
    kernel_thread_t *thread = queue->head;
    if (thread) {
        queue->head = thread->wait_next;
        if (queue->tail == thread)
            queue->tail = NULL;
        thread->wait_next = NULL;
        thread->waiting_on = NULL;
        if (thread->used && thread->state == THREAD_BLOCKED) {
            thread->state = THREAD_READY;
            notify_worker(thread);
        }
    }
    spin_unlock_irqrestore(&pool_lock, saved);
}

void thread_wake_all(thread_wait_queue_t *queue)
{
    bool saved = spin_lock_irqsave(&pool_lock);
    while (queue->head) {
        kernel_thread_t *thread = queue->head;
        queue->head = thread->wait_next;
        if (queue->tail == thread)
            queue->tail = NULL;
        thread->wait_next = NULL;
        thread->waiting_on = NULL;
        if (thread->used && thread->state == THREAD_BLOCKED) {
            thread->state = THREAD_READY;
            notify_worker(thread);
        }
    }
    spin_unlock_irqrestore(&pool_lock, saved);
}

void thread_wake(kernel_thread_t *thread)
{
    if (!thread || !thread->used)
        return;
    bool saved = spin_lock_irqsave(&pool_lock);
    if (thread->waiting_on)
        wait_remove_locked(thread);
    if (thread->state == THREAD_BLOCKED || thread->state == THREAD_SLEEPING) {
        thread->state = THREAD_READY;
        notify_worker(thread);
    }
    spin_unlock_irqrestore(&pool_lock, saved);
}

kernel_thread_t *thread_current(void)
{
    return current;
}

void thread_exit(void)
{
    thread_exit_code(0);
}

void thread_exit_code(int status)
{
    KASSERT(current != NULL);
    kernel_thread_t *thread = current;

    /* `state` becoming DEAD, and waking any joiner, are both deferred to
     * thread_run() alongside pending_state - see switch_to_scheduler().
     * A joiner woken here, before the switch actually happened, would
     * just re-block (thread_join()'s loop re-checks thread_state()), but
     * nothing would wake it a second time once DEAD was for real. */
    thread->exit_status = status;
    thread->pending_state = THREAD_DEAD;
    switch_to_scheduler();
    panic("thread %u resumed after exit", thread->id);
}

int thread_join(kernel_thread_t *thread)
{
    KASSERT(thread != NULL && thread != current && thread->used);
    KASSERT(!thread->detached && thread->joiner == NULL);
    if (thread_state(thread) != THREAD_DEAD) {
        KASSERT(current != NULL);
        bool saved = spin_lock_irqsave(&pool_lock);
        thread->joiner = current;
        spin_unlock_irqrestore(&pool_lock, saved);
        while (thread_state(thread) != THREAD_DEAD)
            thread_block_on(&thread->joiners);
    }

    bool saved = spin_lock_irqsave(&pool_lock);
    int status = thread->exit_status;
    thread->joiner = NULL;
    uint8_t *stack = thread->stack;
    memset(thread, 0, sizeof(*thread));
    spin_unlock_irqrestore(&pool_lock, saved);

    kfree(stack);
    return status;
}

void thread_detach(kernel_thread_t *thread)
{
    if (!thread || !thread->used)
        return;

    bool saved = spin_lock_irqsave(&pool_lock);
    thread->detached = true;
    bool dead = thread->state == THREAD_DEAD;
    uint8_t *stack = dead ? thread->stack : NULL;
    if (dead)
        memset(thread, 0, sizeof(*thread));
    spin_unlock_irqrestore(&pool_lock, saved);

    if (stack)
        kfree(stack);
}

void thread_cancel(kernel_thread_t *thread)
{
    if (!thread || !thread->used)
        return;
    thread->cancel_requested = true;
    thread_wake(thread);
}

bool thread_cancelled(void)
{
    return current && current->cancel_requested;
}

thread_state_t thread_state(const kernel_thread_t *thread)
{
    bool saved = spin_lock_irqsave(&pool_lock);
    thread_state_t state = thread ? thread->state : THREAD_DEAD;
    spin_unlock_irqrestore(&pool_lock, saved);
    return state;
}

/* Scans for one READY thread starting at scheduler_cursor, claims it
 * (THREAD_RUNNING) and advances the cursor, all under pool_lock so two
 * cores can never claim the same thread. this_bsp tells it whether
 * bsp_only threads are eligible here. Returns NULL if nothing is ready. */
static kernel_thread_t *claim_ready_thread(uint64_t now, bool this_is_bsp)
{
    bool saved = spin_lock_irqsave(&pool_lock);
    kernel_thread_t *found = NULL;
    for (size_t scan = 0; scan < ARRAY_SIZE(threads); scan++) {
        size_t index = (scheduler_cursor + scan) % ARRAY_SIZE(threads);
        kernel_thread_t *thread = &threads[index];
        if (!thread->used)
            continue;
        if (thread->bsp_only && !this_is_bsp)
            continue;
        if (thread->state == THREAD_SLEEPING) {
            if (now < thread->wake_at)
                continue;
            thread->state = THREAD_READY;
        }
        if (thread->state != THREAD_READY)
            continue;

        thread->state = THREAD_RUNNING;
        scheduler_cursor = (index + 1) % ARRAY_SIZE(threads);
        found = thread;
        break;
    }
    spin_unlock_irqrestore(&pool_lock, saved);
    return found;
}

size_t thread_run(size_t budget)
{
    size_t ran = 0;
    if (budget == 0 || current)
        return 0;

    bool this_is_bsp = lapic_id() == smp_bsp_apic_id();
    if (this_is_bsp)
        preemption_enabled = true;
    uint64_t now = timer_ticks();

    while (ran < budget) {
        kernel_thread_t *thread = claim_ready_thread(now, this_is_bsp);
        if (!thread)
            break;

        /* The PIT must see current and ESP change together. The worker
         * restores its own IF in bootstrap, switch_to_scheduler or iret. */
        bool enabled = irq_save();
        current = thread;
        /* Only a thread resuming mid-instruction after a timer preemption
         * needs its FPU state restored here - a first-ever run has none
         * to restore, and a thread resuming from a cooperative yield
         * restores its own state right after arch_context_switch() in
         * switch_to_scheduler(). Once claimed, `thread` belongs
         * exclusively to this core, so these fields are safe to read
         * without the lock. */
        bool resuming_irq = thread->started && thread->irq_frame_valid;
        thread->started = true;
        if (resuming_irq)
            arch_fpu_restore(thread->fpu);

        arch_context_switch(&scheduler_context, &thread->context);
        /* A timer IRQ may have switched to a different worker while the
         * scheduler was suspended. Commit the state of the worker that
         * actually returned to this context. */
        thread = current;
        current = NULL;
        irq_restore(enabled);
        KASSERT(thread != NULL);
        ran++;

        /* The switch is now provably finished (arch_context_switch()
         * returned), so this is the one safe place to publish whatever
         * state thread_yield()/sleep()/block()/thread_exit_code() left in
         * pending_state - see switch_to_scheduler(). */
        bool saved = spin_lock_irqsave(&pool_lock);
        thread_state_t new_state = thread->pending_state;
        thread->state = new_state;
        if (new_state == THREAD_BLOCKED && thread->pending_queue) {
            thread_wait_queue_t *queue = thread->pending_queue;
            thread->pending_queue = NULL;
            thread->wait_next = NULL;
            thread->waiting_on = queue;
            if (queue->tail)
                queue->tail->wait_next = thread;
            else
                queue->head = thread;
            queue->tail = thread;
        }
        bool cleanup = new_state == THREAD_DEAD && thread->detached;
        uint8_t *stack = cleanup ? thread->stack : NULL;
        if (cleanup)
            memset(thread, 0, sizeof(*thread));
        spin_unlock_irqrestore(&pool_lock, saved);

        /* A detached thread can never have a joiner (thread_join() and
         * thread_detach() both assert/check the other did not happen
         * first), so skipping this after cleanup loses nothing. */
        if (new_state == THREAD_DEAD && !cleanup)
            thread_wake_all(&thread->joiners);
        if (stack)
            kfree(stack);
    }
    return ran;
}

static void prepare_irq_resume(kernel_thread_t *thread)
{
    uint32_t *slot = (uint32_t *)(thread->stack + THREAD_STACK_SIZE);
    --slot;
    *slot = (uint32_t)(uintptr_t)thread->irq_frame_ptr;
    thread->context.esp = (uint32_t)(uintptr_t)slot;
    thread->context.eip = (uint32_t)(uintptr_t)arch_resume_irq;
}

static void prepare_cooperative_frame(kernel_thread_t *thread)
{
    memset(&thread->irq_frame, 0, sizeof(thread->irq_frame));
    thread->irq_frame.ds = GDT_KERNEL_DATA;
    thread->irq_frame.fs = GDT_KERNEL_DATA;
    thread->irq_frame.gs = GDT_KERNEL_DATA;
    thread->irq_frame.int_no = 32;
    thread->irq_frame.eip = (uint32_t)(uintptr_t)arch_resume_context;
    thread->irq_frame.cs = GDT_KERNEL_CODE;
    thread->irq_frame.eflags = 0x002;
    thread->irq_frame.ss = GDT_KERNEL_DATA;
    /* arch_resume_context reads this straight out of %eax, which isr_common's
     * popa restores from this same frame right before the iret that lands
     * there - no shared global, so two cores resuming a cooperative-yield
     * thread at the same time (the boot processor's PIT and an AP's own
     * local APIC timer) can never race on it. */
    thread->irq_frame.eax = (uint32_t)(uintptr_t)&thread->context;
    thread->irq_frame_ptr = &thread->irq_frame;
}

/* Timer IRQ entry point - the boot processor's PIT (see kernel/arch/x86/
 * idt.c). SMP application processors run thread_run() cooperatively, in a
 * loop, instead - see smp.c:ap_entry() for why. The caller restores the
 * returned frame with iret. */
regs_t *thread_preempt(regs_t *frame)
{
    if (!preemption_enabled || !current ||
        current->state != THREAD_RUNNING)
        return frame;

    kernel_thread_t *old = current;

    bool saved = spin_lock_irqsave(&pool_lock);
    kernel_thread_t *next = NULL;
    for (size_t i = 0; i < ARRAY_SIZE(threads); i++) {
        kernel_thread_t *candidate = &threads[i];
        if (candidate->used && candidate != old &&
            candidate->state == THREAD_READY) {
            next = candidate;
            next->state = THREAD_RUNNING;
            break;
        }
    }
    if (!next) {
        spin_unlock_irqrestore(&pool_lock, saved);
        return frame;
    }

    /* `old` is mid-instruction (interrupted by the timer), so its FPU/SSE
     * state is live in the hardware registers right now and must be
     * captured before anything else can touch it. This - and old->state
     * only turning READY once it is done - stays inside pool_lock: another
     * core's claim_ready_thread() only ever checks state == THREAD_READY,
     * so publishing READY before old->irq_frame_ptr/irq_frame_valid/fpu
     * were actually consistent let a second core resume old from a stale
     * or torn frame the moment two cores had genuine work at once (the
     * `else` branch below, fpu_restore() from a not-yet-fully-saved
     * buffer, or arch_resume_irq() following a stale irq_frame_ptr). */
    arch_fpu_save(old->fpu);
    old->irq_frame_ptr = frame;
    old->irq_frame_valid = true;
    prepare_irq_resume(old);
    old->state = THREAD_READY;
    spin_unlock_irqrestore(&pool_lock, saved);

    current = next;
    if (!next->started || !next->irq_frame_valid) {
        /* Fresh thread, or resuming a cooperative yield: switch_to_scheduler()
         * (or nothing, for a never-started thread) owns restoring FPU state
         * for these cases - see the comment there. */
        prepare_cooperative_frame(next);
        next->irq_frame_valid = false;
    } else {
        arch_fpu_restore(next->fpu);
    }
    next->started = true;
    return next->irq_frame_ptr;
}

size_t thread_active(void)
{
    size_t count = 0;
    for (size_t i = 0; i < ARRAY_SIZE(threads); i++)
        if (threads[i].used && threads[i].state != THREAD_DEAD)
            count++;
    return count;
}

uint64_t thread_next_wakeup(void)
{
    uint64_t next = ~(uint64_t)0;
    bool saved = spin_lock_irqsave(&pool_lock);
    for (size_t i = 0; i < ARRAY_SIZE(threads); i++) {
        if (!threads[i].used)
            continue;
        if (threads[i].state == THREAD_READY || threads[i].state == THREAD_RUNNING) {
            next = 0;
            break;
        }
        if (threads[i].state == THREAD_SLEEPING && threads[i].wake_at < next)
            next = threads[i].wake_at;
    }
    spin_unlock_irqrestore(&pool_lock, saved);
    return next;
}
