/* Lifetime and frame pacing of the graphical session. */
#include <arch/platform.h>
#include <ciel/compositor.h>
#include <ciel/desktop.h>
#include <ciel/desktop_shell.h>
#include <ciel/device/input.h>
#include <ciel/fs/storage.h>
#include <ciel/user_window.h>
#include <ciel/window_manager.h>

static uint64_t next_frame;
static bool pending_full, pending_paint, pending_move;

void desktop_start(void)
{
    frame_stats = (ciel_frame_stats_t){0};
    wm_init();
    desktop_user_window_init();
    shell_build_desktop();
    mouse_set_bounds(gfx_width(), gfx_height());
    compositor_present(true, true);
    next_frame = timer_ticks();
    pending_full = pending_paint = pending_move = false;
}

bool desktop_step(void *context)
{
    UNUSED(context);
    bool moved;
    bool dirty = shell_poll_desktop(&moved);
    if (shell_logout_requested())
        return true;

    /* Polling consumes input and damage flags even on a skipped frame. */
    pending_paint |= dirty;
    pending_move |= moved;
    uint64_t now = timer_ticks();
    if (now < next_frame)
        return false;
    if (pending_move && wm_pointer_captured()) {
        wm_flush_drag();
        pending_paint |= wm_any_dirty();
    }
    pending_full |= wm_take_full_redraw();
    if (pending_paint || pending_move || pending_full) {
        next_frame = now + FRAME_MS;
        compositor_present(pending_paint, pending_full);
        pending_full = pending_paint = pending_move = false;
    }
    return false;
}

/* Shutdown */

NORETURN void desktop_shutdown(bool reboot)
{
    bool failed = storage_sync_all() != FS_OK;
    const char *message = failed ? "Disk sync failed. Check the volume before reuse." :
                          reboot ? "Restarting Ciel..."
                                 : "It is safe to turn off your computer.";
    gfx_clip_reset();
    gfx_clear(RGB(0x14, 0x35, 0x7c));
    widget_icon_name(gfx_width() / 2 - 24, gfx_height() / 2 - 90, 48,
                     "ciel_white");
    gfx_text(gfx_width() / 2 - gfx_text_width(message) / 2, gfx_height() / 2,
             message, RGB(0xf2, 0xf6, 0xff));
    gfx_mark_all_dirty();
    gfx_present();

    klog("[power] %s\n", failed ? message : reboot ? "Restart" : "Shutdown");
    if (failed)
        arch_halt();
    timer_sleep(900);

    if (reboot)
        arch_reboot();
    arch_shutdown();
}
