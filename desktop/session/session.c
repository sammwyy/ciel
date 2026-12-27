/* Lifetime and frame pacing of the graphical session. */
#include <arch/platform.h>
#include <ciel/compositor.h>
#include <ciel/desktop.h>
#include <ciel/desktop_shell.h>
#include <ciel/device/input.h>
#include <ciel/fs/storage.h>
#include <ciel/user_window.h>
#include <ciel/window_manager.h>

static uint64_t last_frame;
static bool pending_full;

void desktop_start(void)
{
    wm_init();
    desktop_user_window_init();
    shell_build_desktop();
    mouse_set_bounds(gfx_width(), gfx_height());
    compositor_present(true, true);
    last_frame = 0;
    pending_full = false;
}

bool desktop_step(void *context)
{
    UNUSED(context);
    bool moved;
    bool dirty = shell_poll_desktop(&moved);

    /* Keep a full repaint request across ticks that skip a frame. */
    pending_full |= wm_take_full_redraw();
    uint64_t now = timer_ticks();
    if ((dirty || moved) && now - last_frame >= 15) {
        last_frame = now;
        compositor_present(dirty, pending_full);
        pending_full = false;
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
