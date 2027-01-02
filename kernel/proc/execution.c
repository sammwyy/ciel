#include "internal.h"
#include <ciel/gfx/graphics.h>
#include <ciel/mm/heap.h>
#include <arch/io.h>
#include <arch/lapic.h>
#include <ciel/mm/memory.h>
#include <ciel/sched/kernel_lock.h>
#include <ciel/sched/smp.h>
#include <ciel/sched/thread.h>
#include <ciel/user_window.h>

#define PROCESS_SLICE_TICKS 10
#define PROCESS_MAX_RUN_TICKS 20
#define PROCESS_BURST_MAX 8

typedef struct {
    uint32_t user_kernel_esp;
    uint64_t run_limit;
    bool user_fx_active;
    uint8_t kernel_fx_raw[FPU_MAX_BYTES + FPU_ALIGNMENT];
} proc_cpu_t;

process_t *proc_current_by_cpu[ACPI_MAX_CPUS];

static proc_cpu_t  bsp_cpu;
static proc_cpu_t *proc_cpus[ACPI_MAX_CPUS];
static size_t      next_slot;
static uint32_t    proc_switches;
static uint32_t    ap_process_runs;
static volatile uint32_t ap_running_count;
static volatile uint32_t proc_ready_hint;
static volatile bool     proc_session_draining;

static inline proc_cpu_t *this_cpu(void)
{
    if (smp_cpu_count() <= 1)
        return &bsp_cpu;
    uint32_t idx = smp_cpu_index();
    proc_cpu_t *c = proc_cpus[idx];
    return c ? c : &bsp_cpu;
}

static inline void *cpu_kernel_fx(proc_cpu_t *c)
{
    return (void *)ALIGN_UP((uintptr_t)c->kernel_fx_raw, FPU_ALIGNMENT);
}

void process_cpu_init_bsp(uint32_t apic_id)
{
    if (apic_id < ACPI_MAX_CPUS)
        proc_cpus[apic_id] = &bsp_cpu;
}

bool process_cpu_init_ap(uint32_t apic_id)
{
    if (apic_id >= ACPI_MAX_CPUS)
        return false;
    if (proc_cpus[apic_id])
        return true;
    proc_cpu_t *c = kcalloc(1, sizeof(*c));
    if (!c)
        return false;
    proc_cpus[apic_id] = c;
    return true;
}

uint32_t process_ap_runs(void)
{
    return __atomic_load_n(&ap_process_runs, __ATOMIC_RELAXED);
}

NORETURN void arch_leave_user(int status)
{
    arch_leave_user_esp(this_cpu()->user_kernel_esp, status);
}

void proc_wake_notify(const process_t *p)
{
    if (smp_cpu_count() <= 1)
        return;
    __atomic_store_n(&proc_ready_hint, 1u, __ATOMIC_RELEASE);
    uint32_t preferred = p ? p->last_cpu : 0;
    uint32_t bsp = smp_bsp_apic_id();
    if (!thread_wake_idle_ap(preferred != bsp ? preferred : ACPI_MAX_CPUS)) {
        if (lapic_id() != bsp)
            lapic_wake(bsp);
    } else if (lapic_id() != bsp && p && p->last_cpu == bsp) {
        lapic_wake(bsp);
    }
}

void proc_nudge_running(const process_t *p)
{
    if (!p || smp_cpu_count() <= 1 || p->state != PROCESS_RUNNING)
        return;
    if (p->running_cpu != lapic_id())
        lapic_wake(p->running_cpu);
}

void proc_drain_aps(bool drain)
{
    __atomic_store_n(&proc_session_draining, drain, __ATOMIC_SEQ_CST);
    if (!drain || smp_cpu_count() <= 1)
        return;
    for (unsigned i = 0; i < proc_slots; i++)
        if (proc_table[i]->state == PROCESS_RUNNING && proc_table[i] != proc_current)
            proc_nudge_running(proc_table[i]);
    while (__atomic_load_n(&ap_running_count, __ATOMIC_ACQUIRE) != 0) {
        kernel_lock_release();
        for (uint32_t i = 0; i < smp_cpu_count(); i++) {
            uint32_t apic = smp_cpu_apic_id(i);
            if (apic != smp_bsp_apic_id() && apic < ACPI_MAX_CPUS && proc_current_by_cpu[apic])
                lapic_wake(apic);
        }
        __asm__ volatile("pause");
        kernel_lock_acquire();
    }
}

bool process_ap_has_work(void)
{
    return !__atomic_load_n(&proc_session_draining, __ATOMIC_ACQUIRE) &&
           __atomic_load_n(&proc_ready_hint, __ATOMIC_ACQUIRE) != 0;
}

/* Allocate on first use, but resume a live SIMD context before iret. A
 * preempted instruction stream can depend on every saved XMM register. */
static void enter_fpu(proc_cpu_t *cpu, process_t *p)
{
    arch_user_fpu_enable();
    arch_fpu_save(cpu_kernel_fx(cpu));
    arch_fpu_restore((void *)ALIGN_UP((uintptr_t)p->fpu, FPU_ALIGNMENT));
    cpu->user_fx_active = true;
}

bool process_fpu_fault(void)
{
    proc_cpu_t *cpu = this_cpu();
    if (!proc_current || cpu->user_fx_active)
        return false;
    if (!proc_current->fpu) {
        proc_current->fpu = kcalloc(1, arch_fpu_size() + FPU_ALIGNMENT - 1);
        if (!proc_current->fpu)
            return false;
        arch_fpu_reset_image((void *)ALIGN_UP((uintptr_t)proc_current->fpu, FPU_ALIGNMENT));
    }
    enter_fpu(cpu, proc_current);
    return true;
}

NORETURN void process_abort(int reason)
{
    klog("[proc] user exception %d\n", reason);
    if (proc_current)
        proc_current->exit_reason = CIEL_EXIT_CRASH;
    arch_leave_user(128 + reason);
}

static bool proc_other_ready(const process_t *cur, uint64_t now, uint32_t *hint_cpu)
{
    for (unsigned i = 0; i < proc_slots; i++) {
        const process_t *c = proc_table[i];
        if (c == cur || c->held || c->stopped || c->hungup || c->pending_kill ||
            c->state == PROCESS_UNUSED || c->state == PROCESS_EXITED ||
            c->state == PROCESS_RUNNING)
            continue;
        if (c->state == PROCESS_READY) {
            if (hint_cpu)
                *hint_cpu = c->last_cpu;
            return true;
        }
        if (c->state == PROCESS_BLOCKED) {
            if (c->blocked_audio || c->threads) {
                if (hint_cpu)
                    *hint_cpu = c->last_cpu;
                return true;
            }
            if (c->wait_set && (c->wait_set->changed || now >= c->wait_set->deadline ||
                                display_dev_input_ready(c->pid))) {
                if (hint_cpu)
                    *hint_cpu = c->last_cpu;
                return true;
            }
            if (c->blocked_io && c->read_timer.deadline && now >= c->read_timer.deadline) {
                if (hint_cpu)
                    *hint_cpu = c->last_cpu;
                return true;
            }
        }
    }
    return false;
}

/* Called from int 0x80 with kernel_lock already held. */
void process_maybe_preempt(regs_t *frame)
{
    process_t *p = proc_current;
    if (!p || (frame->cs & 3) != 3)
        return;
    bool force = p->pending_kill || p->hungup ||
                 __atomic_load_n(&proc_session_draining, __ATOMIC_RELAXED);
    uint64_t now = timer_ticks();
    if (!force && now < p->deadline)
        return;
    proc_cpu_t *cpu = this_cpu();
    if (!force && now < cpu->run_limit && !proc_other_ready(p, now, NULL)) {
        p->deadline = now + PROCESS_SLICE_TICKS;
        return;
    }
    memcpy(&p->frame, frame, sizeof(*frame));
    p->state = PROCESS_READY;
    arch_leave_user(0);
}

/* Called from BSP timer IRQ (IRQ0 or LAPIC_TIMER_VECTOR). Never spins on kernel_lock. */
void process_on_tick(regs_t *frame)
{
    process_t *p = proc_current;
    if (p)
        p->cpu_ticks += timer_tick_step();

    uint64_t now = timer_ticks();
    if (smp_cpu_count() > 1 && timer_lapic_period() == 0) {
        uint32_t bsp = smp_bsp_apic_id();
        uint32_t n = smp_cpu_count();
        for (uint32_t i = 0; i < n; i++) {
            uint32_t apic = smp_cpu_apic_id(i);
            if (apic == bsp || apic >= ACPI_MAX_CPUS)
                continue;
            process_t *ap = __atomic_load_n(&proc_current_by_cpu[apic], __ATOMIC_RELAXED);
            if (ap && now >= ap->deadline)
                lapic_wake(apic);
        }
    }

    if (!p || (frame->cs & 3) != 3)
        return;
    bool force = p->pending_kill || p->hungup ||
                 __atomic_load_n(&proc_session_draining, __ATOMIC_RELAXED);
    if (!force && now < p->deadline)
        return;
    if (!kernel_lock_trylock())
        return;
    proc_cpu_t *cpu = this_cpu();
    if (!force && now < cpu->run_limit && !proc_other_ready(p, now, NULL)) {
        p->deadline = now + PROCESS_SLICE_TICKS;
        kernel_lock_release();
        return;
    }
    memcpy(&p->frame, frame, sizeof(*frame));
    p->state = PROCESS_READY;
    arch_leave_user(0);
}

/* Called from AP LAPIC timer or wake IPI. Never spins on kernel_lock. */
void process_on_ap_tick(regs_t *frame)
{
    process_t *p = proc_current;
    if (!p || (frame->cs & 3) != 3)
        return;
    uint64_t now = timer_ticks();
    if (now > p->slice_start) {
        p->cpu_ticks += (uint32_t)(now - p->slice_start);
        p->slice_start = now;
    }
    bool force = p->pending_kill || p->hungup ||
                 __atomic_load_n(&proc_session_draining, __ATOMIC_RELAXED);
    unsigned period = timer_lapic_period();
    if (!force && now < p->deadline) {
        if (period) {
            uint32_t rem = (uint32_t)(p->deadline - now);
            lapic_timer_set(period * (rem ? rem : 1u), false);
        }
        return;
    }
    if (!kernel_lock_trylock()) {
        if (period)
            lapic_timer_set(period, false);
        return;
    }
    proc_cpu_t *cpu = this_cpu();
    if (!force && now < cpu->run_limit && !proc_other_ready(p, now, NULL)) {
        p->deadline = now + PROCESS_SLICE_TICKS;
        if (period)
            lapic_timer_set(period * PROCESS_SLICE_TICKS, false);
        kernel_lock_release();
        return;
    }
    memcpy(&p->frame, frame, sizeof(*frame));
    p->state = PROCESS_READY;
    arch_leave_user(0);
}

uint64_t process_next_wakeup(void)
{
    uint64_t next = ~(uint64_t)0;
    uint64_t now = timer_ticks();
    for (unsigned i = 0; i < proc_slots; i++) {
        process_t *p = proc_table[i];
        if (p->stopped || p->held || p->state == PROCESS_UNUSED || p->state == PROCESS_EXITED)
            continue;
        if (p->state == PROCESS_RUNNING) {
            /* Running on an AP: let BSP sleep briefly instead of busy-spinning,
             * while still waking periodically for clock/housekeeping ticks. */
            next = MIN(next, now + 8);
            continue;
        }
        if (p->state != PROCESS_BLOCKED || p->hungup || p->pending_kill || p->blocked_audio)
            return 0;
        if (p->threads)
            next = MIN(next, proc_threads_deadline(p));
        if (p->blocked_io && p->read_timer.deadline)
            next = MIN(next, p->read_timer.deadline);
        if (p->wait_set) {
            if (p->wait_set->changed || display_dev_input_ready(p->pid))
                return 0;
            next = MIN(next, p->wait_set->deadline);
        }
    }
    return next;
}

uint32_t process_context_switches(void)
{
    return __atomic_load_n(&proc_switches, __ATOMIC_RELAXED);
}

static bool prepare_candidate(process_t *candidate, uint64_t now)
{
    if (candidate->held || candidate->stopped || candidate->hungup || candidate->pending_kill ||
        candidate->state == PROCESS_UNUSED || candidate->state == PROCESS_EXITED ||
        candidate->state == PROCESS_RUNNING)
        return false;
    if (candidate->state == PROCESS_BLOCKED && candidate->wait_set)
        proc_check_wait_set(candidate);
    if (candidate->state == PROCESS_BLOCKED && candidate->blocked_io &&
        candidate->read_timer.deadline &&
        now >= candidate->read_timer.deadline) {
        candidate->blocked_io = NULL;
        candidate->state = PROCESS_READY;
    }
    return (candidate->state == PROCESS_READY || candidate->state == PROCESS_BLOCKED) &&
           proc_threads_pick(candidate);
}

static process_t *pick_runnable(uint32_t my_apic, uint64_t now)
{
    if (!proc_slots)
        return NULL;
    /* Soft-affinity pass on SMP: prefer a ready task whose cache/TLB was last
     * warm on this core before stealing work from another core. */
    if (smp_cpu_count() > 1) {
        for (size_t i = 0; i < proc_slots; i++) {
            size_t slot = (next_slot + i) % proc_slots;
            process_t *c = proc_table[slot];
            if (c->last_cpu == my_apic && prepare_candidate(c, now)) {
                next_slot = (slot + 1) % proc_slots;
                return c;
            }
        }
    }
    for (size_t i = 0; i < proc_slots; i++) {
        if (++next_slot >= proc_slots)
            next_slot = 0;
        process_t *c = proc_table[next_slot];
        if (prepare_candidate(c, now))
            return c;
    }
    return NULL;
}

static void run_one(process_t *p, proc_cpu_t *cpu, uint32_t my_apic, bool is_bsp,
                    process_t **active_space)
{
    if (p->code.pending && !proc_page_in(p)) {
        if (*active_space) {
            user_space_kernel();
            *active_space = NULL;
        }
        klog("[page] unable to page in pid %u\n", p->pid);
        p->state = PROCESS_EXITED;
        p->status = 142;
        p->exit_reason = CIEL_EXIT_CRASH;
        proc_release(p);
        proc_complete(p);
        return;
    }

    bool interrupts = irq_save();
    __atomic_fetch_add(&proc_switches, 1, __ATOMIC_RELAXED);
    p->state = PROCESS_RUNNING;
    p->running_cpu = (uint8_t)my_apic;
    p->last_cpu = (uint8_t)my_apic;
    uint64_t now = timer_ticks();
    p->slice_start = now;
    p->deadline = now + PROCESS_SLICE_TICKS;
    cpu->run_limit = now + PROCESS_MAX_RUN_TICKS;
    __atomic_store_n(proc_current_slot(), p, __ATOMIC_RELEASE);
    if (!is_bsp) {
        __atomic_fetch_add(&ap_running_count, 1, __ATOMIC_SEQ_CST);
        __atomic_fetch_add(&ap_process_runs, 1, __ATOMIC_RELAXED);
    }

    /* If more runnable work exists on SMP, wake an idle AP to run it in parallel. */
    uint32_t other_cpu = ACPI_MAX_CPUS;
    if (smp_cpu_count() > 1 && proc_other_ready(p, now, &other_cpu)) {
        __atomic_store_n(&proc_ready_hint, 1u, __ATOMIC_RELEASE);
        thread_wake_idle_ap(other_cpu);
    }

    if (*active_space != p) {
        user_space_activate(&p->space);
        *active_space = p;
    }
    proc_finish_wait(p);
    gdt_set_kernel_stack((uintptr_t)p->kernel_stack +
                         PROCESS_KERNEL_STACK_FRAMES * 4096);
    gdt_set_user_tls(proc_thread_tls(p));
    gdt_set_user_fs(p->fs_base);
    int status = proc_signal_enter(p);
    if (p->fpu)
        enter_fpu(cpu, p);
    else
        arch_user_fpu_disable();

    unsigned period = !is_bsp ? timer_lapic_period() : 0;
    if (period)
        lapic_timer_set(period * PROCESS_SLICE_TICKS, false);

    if (!p->started) {
        p->started = true;
        klog("[proc] entering ring 3 at 0x%08x (cpu %u)\n", (uint32_t)p->entry, my_apic);
        kernel_lock_release();
        status = arch_enter_user(p->entry, p->user_sp, &cpu->user_kernel_esp);
    } else if (!status) {
        kernel_lock_release();
        status = arch_resume_user(&p->frame, &cpu->user_kernel_esp);
    }

    /* Returned via arch_leave_user() (IF=0, kernel_lock held) or early signal exit. */
    if (!is_bsp) {
        if (period)
            lapic_timer_set(0, false);
        uint64_t end = timer_ticks();
        if (end > p->slice_start)
            p->cpu_ticks += (uint32_t)(end - p->slice_start);
        __atomic_fetch_sub(&ap_running_count, 1, __ATOMIC_SEQ_CST);
    }
    arch_user_fpu_enable();
    if (cpu->user_fx_active) {
        arch_fpu_save((void *)ALIGN_UP((uintptr_t)p->fpu, FPU_ALIGNMENT));
        arch_fpu_restore(cpu_kernel_fx(cpu));
        cpu->user_fx_active = false;
    }
    __atomic_store_n(proc_current_slot(), NULL, __ATOMIC_RELEASE);
    proc_signal_restore(p);
    proc_threads_save(p);
    bool killed = false;
    if (p->pending_kill && p->state != PROCESS_EXITED) {
        p->pending_kill = false;
        p->state = PROCESS_RUNNING;
        status = (int)p->pending_kill_status;
        killed = true;
    }
    if (p->state == PROCESS_RUNNING) {
        user_space_kernel();
        *active_space = NULL;
        p->status = status;
        if (!p->exit_reason)
            p->exit_reason = CIEL_EXIT_NORMAL;
        p->state = PROCESS_EXITED;
        if (killed)
            klog("[proc] killed pid %u\n", p->pid);
        else
            klog("[proc] ring 3 exit status %d\n", status);
        unsigned pages = user_space_pages(&p->space);
        proc_release(p);
        klog("[mem ] exit %s: %u mapped pages, %u KiB free, %u KiB peak, libs %u active/%u idle pages\n",
             p->executable, pages, (unsigned)(pmm_free_bytes() / 1024), pmm_peak_kib(),
             dynlink_pages(true), dynlink_pages(false));
        proc_complete(p);
    } else if (!is_bsp && *active_space) {
        /* Never keep a user CR3 loaded on an AP after dropping kernel_lock. */
        user_space_kernel();
        *active_space = NULL;
    }
    irq_restore(interrupts);
}

void process_schedule(void)
{
    if (proc_current || thread_current() || lapic_id() != smp_bsp_apic_id())
        return;
    proc_network_wake();
    for (unsigned i = 0; i < proc_slots; i++) {
        process_t *p = proc_table[i];
        if (p->hungup && p->state != PROCESS_EXITED)
            process_kill(p->pid);
        else if (p->pending_kill && (p->state == PROCESS_READY || p->state == PROCESS_BLOCKED)) {
            p->pending_kill = false;
            proc_terminate(p, p->pending_kill_status);
        }
    }

    uint32_t my_apic = smp_bsp_apic_id();
    proc_cpu_t *cpu = this_cpu();
    uint64_t burst_start = timer_ticks();
    process_t *active_space = NULL;

    for (unsigned burst = 0; burst < PROCESS_BURST_MAX; burst++) {
        uint64_t now = timer_ticks();
        process_t *p = pick_runnable(my_apic, now);
        if (!p)
            break;
        run_one(p, cpu, my_apic, true, &active_space);

        /* Yield back to the kernel loop once a few ms pass so audio/gfx stay crisp. */
        if (timer_ticks() - burst_start >= 4)
            break;
    }

    if (active_space)
        user_space_kernel();
}

size_t process_schedule_ap(void)
{
    if (proc_current || thread_current() ||
        __atomic_load_n(&proc_session_draining, __ATOMIC_ACQUIRE))
        return 0;

    kernel_lock_acquire();
    if (__atomic_load_n(&proc_session_draining, __ATOMIC_ACQUIRE)) {
        kernel_lock_release();
        return 0;
    }
    uint32_t my_apic = smp_cpu_index();
    proc_cpu_t *cpu = this_cpu();
    uint64_t now = timer_ticks();
    process_t *p = pick_runnable(my_apic, now);
    if (!p) {
        __atomic_store_n(&proc_ready_hint, 0u, __ATOMIC_RELEASE);
        kernel_lock_release();
        return 0;
    }
    process_t *active_space = NULL;
    run_one(p, cpu, my_apic, false, &active_space);
    if (active_space)
        user_space_kernel();
    kernel_lock_release();
    return 1;
}
