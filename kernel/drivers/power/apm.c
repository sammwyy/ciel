/* Intel/Microsoft APM 1.2, chapter 4. No ACPI or runtime INT 15h. */
#include <arch/apm.h>
#include <arch/platform.h>
#include <ciel/device/battery.h>
#include <ciel/device/driver.h>
#include <ciel/lib/string.h>

static apm_interface_t *bios;

static void sample(ciel_battery_t *b)
{
    apm_result_t r;
    if (!bios->call(0x0a, 1, 0, &r))
        return;
    unsigned ac = r.bx >> 8, flags = r.cx >> 8, percent = r.cx & 255;
    b->source = CIEL_BATTERY_APM;
    if (ac <= 1)
        b->flags = CIEL_AC_KNOWN | (ac ? CIEL_AC_ONLINE : 0);
    if (flags & 0xf0)
        return;
    b->packs = 1; /* combined system battery, not individual bays */
    if (percent <= 100) {
        b->flags |= CIEL_BATTERY_LEVEL;
        b->percent = percent;
    }
    if (flags & 8)
        b->flags |= CIEL_BATTERY_CHARGING;
    else if (!ac)
        b->flags |= CIEL_BATTERY_DISCHARGING;
    if (flags & 4)
        b->flags |= CIEL_BATTERY_CRITICAL;
}

static void events(void)
{
    apm_result_t r;
    for (unsigned i = 0; i < 8 && bios->call(0x0b, 0, 0, &r); i++)
        if (r.bx == 1 || r.bx == 2 || r.bx == 9 || r.bx == 10)
            bios->call(7, 1, 5, NULL); /* reject standby and suspend */
}

static void poweroff(void)
{
    klog("[apm ] requesting system off\n");
    if (!bios->call(7, 1, 3, NULL))
        klog("[apm ] power off rejected\n");
    /* If firmware returned, never try the emulator ACPI ports as well. */
    arch_halt();
}

static bool match(const kernel_device_t *d) { return !strcmp(d->name, "apm:bios"); }

static bool probe(kernel_device_t *d)
{
    apm_interface_t *api = d->bus_data;
    apm_result_t r;
    if (!api->call(0x0e, 0, 0x0102, &r) || r.ax != 0x0102 ||
        !api->call(0x0a, 1, 0, &r))
        return false;
    bios = api;
    bios->events = events;
    battery_attach(sample, poweroff);
    klog("[apm ] BIOS 1.2 protected interface, AC=%u\n", r.bx >> 8);
    return true;
}

static kernel_driver_t driver = {
    .name = "apm", .bus = DEVICE_BUS_APM, .match = match, .probe = probe
};
DEVICE_MODULE(driver, INIT_FALLBACK);
