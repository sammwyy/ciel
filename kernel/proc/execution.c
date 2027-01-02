#include "internal.h"
#include <ciel/gfx/graphics.h>
#include <ciel/mm/heap.h>
#include <arch/io.h>
#include <arch/lapic.h>
#include <ciel/mm/memory.h>
#include <ciel/sched/smp.h>
#include <ciel/sched/thread.h>
#include <ciel/user_window.h>

#define PROCESS_SLICE_TICKS 10
#define PROCESS_MAX_RUN_TICKS 20
#define PROCESS_BURST_MAX 8

process_t *proc_current;
static uint8_t kernel_fx[FPU_MAX_BYTES] __attribute__((aligned(FPU_ALIGNMENT)));
static bool user_fx_active;
static uint64_t proc_run_limit;

static size_t next_slot;

/* Allocate on first use, but resume a live SIMD context before iret. A
 * preempted instruction stream can depend on every saved XMM register. */
static void enter_fpu(process_t *p)
{
    arch_user_fpu_enable();
    arch_fpu_save(kernel_fx);
    arch_fpu_restore((void *)ALIGN_UP((uintptr_t)p->fpu, FPU_ALIGNMENT));
    user_fx_active = true;
}

bool process_fpu_fault(void)
{
    if (!proc_current || user_fx_active)
        return false;
    if (!proc_current->fpu) {
        proc_current->fpu = kcalloc(1, arch_fpu_size() + FPU_ALIGNMENT - 1);
        if (!proc_current->fpu)
            return false;
        arch_fpu_reset_image((void *)ALIGN_UP((uintptr_t)proc_current->fpu, FPU_ALIGNMENT));
    }
    enter_fpu(proc_current);
    return true;
}

NORETURN void process_abort(int reason)
{
    klog("[proc] user exception %d\n", reason);
    if (proc_current)
        proc_current->exit_reason = CIEL_EXIT_CRASH;
    arch_leave_user(128 + reason);
}

static bool proc_other_ready(const process_t *cur, uint64_t now)
{
    for (unsigned i = 0; i < proc_slots; i++) {
        const process_t *c = proc_table[i];
        if (c == cur || c->held || c->stopped || c->hungup ||
            c->state == PROCESS_UNUSED || c->state == PROCESS_EXITED)
            continue;
        if (c->state == PROCESS_READY)
            return true;
        if (c->state == PROCESS_BLOCKED) {
            if (c->blocked_audio || c->threads)
                return true;
            if (c->wait_set && (c->wait_set->changed || now >= c->wait_set->deadline ||
                                display_dev_input_ready(c->pid)))
                return true;
            if (c->blocked_io && c->read_timer.deadline && now >= c->read_timer.deadline)
                return true;
        }
    }
    return false;
}

void process_maybe_preempt(regs_t *frame)
{
    if (!proc_current || (frame->cs & 3) != 3)
        return;
    uint64_t now = timer_ticks();
    if (now < proc_current->deadline)
        return;
    /* Avoid pointless CR3 TLB flush + FPU save/restore when no other process
     * needs the CPU yet, while still capping uninterrupted runs for kernel I/O. */
    if (now < proc_run_limit && !proc_other_ready(proc_current, now)) {
        proc_current->deadline = now + PROCESS_SLICE_TICKS;
        return;
    }
    memcpy(&proc_current->frame, frame, sizeof(*frame));
    proc_current->state = PROCESS_READY;
    arch_leave_user(0);
}

void process_on_tick(regs_t *frame)
{
    if (proc_current)
        proc_current->cpu_ticks += timer_tick_step();
    process_maybe_preempt(frame);
}

uint64_t process_next_wakeup(void)
{
    uint64_t next = ~(uint64_t)0;
    for (unsigned i = 0; i < proc_slots; i++) {
        process_t *p = proc_table[i];
        if (p->stopped || p->held || p->state == PROCESS_UNUSED || p->state == PROCESS_EXITED)
            continue;
        if (p->state != PROCESS_BLOCKED || p->hungup || p->blocked_audio)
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

static uint32_t proc_switches;

uint32_t process_context_switches(void)
{
    return proc_switches;
}

void process_schedule(void)
{
    if (proc_current || thread_current() || lapic_id() != smp_bsp_apic_id())
        return;
    proc_network_wake();
    for (unsigned i = 0; i < proc_slots; i++)
        if (proc_table[i]->hungup && proc_table[i]->state != PROCESS_EXITED)
            process_kill(proc_table[i]->pid);

    uint64_t burst_start = timer_ticks();
    process_t *active_space = NULL;

    for (unsigned burst = 0; burst < PROCESS_BURST_MAX; burst++) {
        process_t *p = NULL;
        for (size_t i = 0; i < proc_slots; i++) {
            if (++next_slot >= proc_slots)
                next_slot = 0;
            process_t *candidate = proc_table[next_slot];
            if (candidate->held || candidate->stopped || candidate->hungup)
                continue;
            if (candidate->state == PROCESS_BLOCKED && candidate->wait_set)
                proc_check_wait_set(candidate);
            if (candidate->state == PROCESS_BLOCKED && candidate->blocked_io &&
                candidate->read_timer.deadline &&
                timer_ticks() >= candidate->read_timer.deadline) {
                candidate->blocked_io = NULL;
                candidate->state = PROCESS_READY;
            }
            if ((candidate->state == PROCESS_READY || candidate->state == PROCESS_BLOCKED) &&
                proc_threads_pick(candidate)) {
                p = candidate;
                break;
            }
        }
        if (!p)
            break;

        if (p->code.pending && !proc_page_in(p)) {
            if (active_space) {
                user_space_kernel();
                active_space = NULL;
            }
            klog("[page] unable to page in pid %u\n", p->pid);
            p->state = PROCESS_EXITED;
            p->status = 142;
            p->exit_reason = CIEL_EXIT_CRASH;
            proc_release(p);
            proc_complete(p);
            break;
        }
        bool interrupts = irq_save();
        proc_switches++;
        proc_current = p;
        p->state = PROCESS_RUNNING;
        uint64_t now = timer_ticks();
        p->deadline = now + PROCESS_SLICE_TICKS;
        proc_run_limit = now + PROCESS_MAX_RUN_TICKS;
        if (active_space != p) {
            user_space_activate(&p->space);
            active_space = p;
        }
        proc_finish_wait(p);
        gdt_set_kernel_stack((uintptr_t)p->kernel_stack +
                             PROCESS_KERNEL_STACK_FRAMES * 4096);
        gdt_set_user_tls(proc_thread_tls(p));
        gdt_set_user_fs(p->fs_base);
        int status = proc_signal_enter(p);
        if (p->fpu)
            enter_fpu(p);
        else
            arch_user_fpu_disable();
        if (!p->started) {
            p->started = true;
            klog("[proc] entering ring 3 at 0x%08x\n", (uint32_t)p->entry);
            status = arch_enter_user(p->entry, p->user_sp);
        } else if (!status) {
            status = arch_resume_user(&p->frame);
        }
        arch_user_fpu_enable();
        if (user_fx_active) {
            arch_fpu_save((void *)ALIGN_UP((uintptr_t)p->fpu, FPU_ALIGNMENT));
            arch_fpu_restore(kernel_fx);
            user_fx_active = false;
        }
        proc_current = NULL;
        proc_signal_restore(p);
        proc_threads_save(p);
        if (p->state == PROCESS_RUNNING) {
            user_space_kernel();
            active_space = NULL;
            p->status = status;
            if (!p->exit_reason)
                p->exit_reason = CIEL_EXIT_NORMAL;
            p->state = PROCESS_EXITED;
            klog("[proc] ring 3 exit status %d\n", status);
            unsigned pages = user_space_pages(&p->space);
            proc_release(p);
            klog("[mem ] exit %s: %u mapped pages, %u KiB free, %u KiB peak, libs %u active/%u idle pages\n",
                 p->executable, pages, (unsigned)(pmm_free_bytes() / 1024), pmm_peak_kib(),
                 dynlink_pages(true), dynlink_pages(false));
            proc_complete(p);
        }
        irq_restore(interrupts);

        /* Yield back to the kernel loop once a few ms pass so audio/gfx stay crisp. */
        if (timer_ticks() - burst_start >= 4)
            break;
    }

    if (active_space)
        user_space_kernel();
}
