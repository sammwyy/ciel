#include <ciel/arch.h>
#include <ciel/async.h>
#include <ciel/audio.h>
#include <ciel/bus.h>
#include <ciel/block.h>
#include <ciel/dynlink.h>
#include <ciel/mm.h>
#include <ciel/fs.h>
#include <ciel/process.h>
#include <ciel/runloop.h>
#include <ciel/thread.h>
#include <ciel/timer.h>
#include <ciel/uhci.h>

bool kernel_loop_step(kernel_ui_tick_t ui_tick, void *context)
{
    audio_poll();
    process_audio_wake();
    /* Keep deferred work bounded so input and drawing get a turn. */
    bus_dispatch(16);
    async_run(8);
    thread_run(8);
    uhci_poll_disconnect();
    process_schedule();
    fs_io_poll();
    fs_reclaim();
    if (pmm_free_bytes() < 512 * 1024) {
        dynlink_reclaim();
        process_reclaim_text();
    }
    if (pmm_free_bytes() < 128 * 1024)
        block_reclaim();
    ktimer_poll(4);
    return ui_tick && ui_tick(context);
}

static volatile bool loop_halted;
static volatile uint32_t idle_ticks;

void kernel_loop_account_tick(void)
{
    if (loop_halted)
        idle_ticks++;
}

uint32_t kernel_loop_idle_ticks(void)
{
    return idle_ticks;
}

void kernel_loop_run(kernel_ui_tick_t ui_tick, void *context)
{
    for (;;) {
        if (kernel_loop_step(ui_tick, context))
            return;
        loop_halted = true;
        arch_idle();
        loop_halted = false;
    }
}
