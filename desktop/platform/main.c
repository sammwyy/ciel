/* Standalone Ring-3 Desktop Server (/system/bin/desktop.elf).
 *
 * Acquires the kernel display/input device, binds the named "ciel.desktop"
 * IPC service, runs the Ciel compositor, window manager and shell entirely
 * in Ring 3, and cleanly restores the console on logout or safe shutdown. */
#include <ciel/api.h>
#include <arch/platform.h>
#include <ciel/compositor.h>
#include <ciel/desktop.h>
#include <ciel/desktop_shell.h>
#include <ciel/gfx/graphics.h>
#include <ciel/kernel.h>
#include <ciel/preferences.h>
#include <ciel/window_manager.h>
#include <signal.h>
#include <stdlib.h>

extern bool r3_gfx_acquire(void);
extern void r3_gfx_release(bool restore_console);
extern void r3_input_pump(void);
extern bool r3_ipc_init(void);
extern void r3_ipc_shutdown(void);
extern bool r3_ipc_poll(int timeout_ms);
extern void r3_ipc_flush_events(void);

static volatile sig_atomic_t stop_requested;

static void on_stop_signal(int sig)
{
    (void)sig;
    stop_requested = 1;
}

int main(void)
{
    signal(SIGTERM, on_stop_signal);
    signal(SIGINT, on_stop_signal);

    klog("[desktop] starting Ring-3 desktop server (pid %d)", ciel_getpid());

    if (!r3_gfx_acquire()) {
        klog("[desktop] failed to acquire display device");
        return 1;
    }

    if (!r3_ipc_init()) {
        klog("[desktop] failed to bind IPC service ciel.desktop");
        r3_gfx_release(true);
        return 1;
    }

    preferences_load();
    desktop_start();
    {
        ciel_system_info_t si;
        if (ciel_sysinfo(&si) == 0)
            klog("[mem ] desktop: %u KiB free, %u KiB total",
                 si.memory_free_kib, si.memory_total_kib);
    }
    klog("[desktop] Ring-3 desktop active (%dx%d)", gfx_width(), gfx_height());

    bool polled = false;
    bool input_ready = true;
    while (!stop_requested) {
        if (!polled)
            input_ready |= r3_ipc_poll(0);
        if (input_ready)
            r3_input_pump();
        if (desktop_step(NULL))
            break;
        r3_ipc_flush_events();

        uint64_t next = desktop_next_wakeup();
        uint64_t now = timer_ticks();
        int wait_ms = 0;
        if (next > now) {
            uint64_t diff = next - now;
            wait_ms = diff > 250 ? 250 : (int)diff;
        }
        if (wait_ms > 0) {
            input_ready = r3_ipc_poll(wait_ms);
            polled = true;
        } else {
            input_ready = true;
            polled = false;
        }
    }

    klog("[desktop] shutting down cleanly (signal=%d logout=%d)",
         (int)stop_requested, (int)shell_logout_requested());

    bool logout = shell_logout_requested();
    if (logout) {
        preferences_logout();
        ciel_ioctl(0, CIEL_IOCTL_POWER_ACTION, CIEL_ACTION_LOGOUT);
    } else if (stop_requested) {
        (void)session_sync();
        ciel_ioctl(0, CIEL_IOCTL_CONSOLE_HANDOFF, 1u);
    }

    r3_ipc_shutdown();
    icon_cache_clear();
    r3_gfx_release(!logout);
    return 0;
}
