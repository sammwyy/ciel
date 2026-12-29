#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include "../../kernel/drivers/power/apm.c"

static unsigned version, rejected, powered_off;
static bool status_ok;
static apm_result_t status;
static void (*read_status)(ciel_battery_t *);
static void (*shutdown)(void);
static jmp_buf halted;

void arch_halt(void) { longjmp(halted, 1); }
bool driver_register(kernel_driver_t *drv) { return true; }
void klog(const char *fmt, ...) {}
void battery_attach(void (*read)(ciel_battery_t *), void (*off)(void))
{
    read_status = read;
    shutdown = off;
}

static bool invoke(unsigned fn, unsigned device, unsigned value, apm_result_t *r)
{
    if (fn == 0x0e) {
        assert(!device && value == 0x0102);
        r->ax = version;
    } else if (fn == 0x0a) {
        assert(device == 1 && !value);
        *r = status;
        return status_ok;
    } else if (fn == 0x0b) {
        r->bx = 2; /* firmware repeats suspend requests indefinitely */
    } else {
        assert(fn == 7 && device == 1 && (value == 3 || value == 5));
        if (value == 3)
            powered_off++;
        else
            rejected++;
    }
    return true;
}

static void check(unsigned bx, unsigned cx, unsigned packs, unsigned flags, unsigned level)
{
    status = (apm_result_t){0, bx, cx};
    ciel_battery_t b = {0};
    read_status(&b);
    assert(b.packs == packs && b.flags == flags && b.percent == level);
}

int main(void)
{
    apm_interface_t api = {.call = invoke};
    kernel_device_t dev = {.name = "apm:bios", .bus = DEVICE_BUS_APM, .bus_data = &api};
    assert(driver.match(&dev));
    version = 0x0101;
    assert(!driver.probe(&dev) && !api.events && !shutdown);
    version = 0x0102;
    assert(!driver.probe(&dev) && !api.events && !shutdown);
    status_ok = true;
    assert(driver.probe(&dev));
    check(0x01ff, 0x80ff, 0, CIEL_AC_KNOWN | CIEL_AC_ONLINE, 0);
    check(0xffff, 0xffff, 0, 0, 0);
    check(0x0002, 0x0404, 1, CIEL_AC_KNOWN | CIEL_BATTERY_DISCHARGING |
          CIEL_BATTERY_LEVEL | CIEL_BATTERY_CRITICAL, 4);
    check(0x0103, 0x08ff, 1, CIEL_AC_KNOWN | CIEL_AC_ONLINE | CIEL_BATTERY_CHARGING, 0);
    status_ok = false;
    check(0x0002, 0x0404, 0, 0, 0);
    api.events();
    assert(rejected == 8 && !powered_off);
    if (!setjmp(halted))
        shutdown();
    assert(powered_off == 1);
    puts("APM 1.2: negotiation, failed reads, charge, bounded events and power off: OK");
}
