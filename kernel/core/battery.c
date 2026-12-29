/* Firmware is polled on the BSP only. Apps and the tray share a snapshot. */
#include <arch/platform.h>
#include <ciel/device/battery.h>
#include <ciel/kernel.h>
#include <ciel/lib/string.h>
#include <ciel/preferences.h>

static void (*sample)(ciel_battery_t *);
static void (*poweroff)(void);
static ciel_battery_t current;
static uint64_t shutdown_at;

uint64_t battery_shutdown_at(void)
{
    return shutdown_at;
}

void battery_attach(void (*read)(ciel_battery_t *), void (*shutdown)(void))
{
    sample = read;
    poweroff = shutdown;
}

void battery_poweroff(void)
{
    if (poweroff)
        poweroff();
}

const ciel_battery_t *battery_status(void)
{
    return &current;
}

void battery_poll(uint64_t now)
{
    static uint64_t next;
    if (!sample || now < next)
        return;
    next = now + 5000;
    ciel_battery_t b = {0};
    sample(&b);
    if (memcmp(&b, &current, sizeof(b))) {
        current = b;
        klog("[batt] source=%u packs=%u flags=%x level=%u\n",
             b.source, b.packs, b.flags, b.percent);
    }

    /* Require fresh discharging samples throughout the grace period.
     * A missing pack, failed read or restored power cancels the shutdown. */
    if (!b.packs || !(b.flags & CIEL_BATTERY_DISCHARGING) ||
        (b.flags & (CIEL_AC_ONLINE | CIEL_BATTERY_CHARGING)) ||
        (!(b.flags & CIEL_BATTERY_CRITICAL) &&
         (!(b.flags & CIEL_BATTERY_LEVEL) || b.percent > 5))) {
        if (shutdown_at)
            klog("[batt] shutdown cancelled\n");
        shutdown_at = 0;
    } else if (!shutdown_at) {
        shutdown_at = now + 20000;
        klog("[batt] critical battery, shutdown in 20 seconds\n");
    } else if (now >= shutdown_at) {
        shutdown_at = 0;
        next = now + 10000;
        if (session_sync()) {
            klog("[batt] sync failed, retrying later\n");
            return;
        }
        klog("[batt] critical shutdown\n");
        arch_shutdown();
    }
}
