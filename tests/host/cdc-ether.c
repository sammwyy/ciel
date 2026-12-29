#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <ciel/types.h>

#define CIEL_IO_H
static bool irq_save(void) { return true; }
static void irq_restore(bool saved) { assert(saved); }
#include "../../kernel/drivers/net/cdc-ether.c"

static const usb_network_t *driver;
static const ethernet_backend_t *link;
static unsigned configured, alternate, filter;
static bool stall;
static const char *station_id = "0254ABCDef12";
static uint8_t config[] = {
    9, 2, 68, 0, 2, 3, 0, 128, 25,
    9, 4, 2, 0, 0, 2, 6, 0, 0,
    5, 0x24, 6, 2, 4,
    13, 0x24, 15, 7, 0, 0, 0, 0, 0xea, 5, 0, 0, 0,
    9, 4, 4, 0, 0, 10, 0, 0, 0,
    9, 4, 4, 2, 2, 10, 0, 0, 0,
    7, 5, 0x83, 2, 64, 0, 0,
    7, 5, 4, 2, 64, 0, 0
};

bool wifi_present(void) { return false; }
bool ethernet_available(void) { return link != NULL; }
void ethernet_attach(const ethernet_backend_t *b) { link = b; }
void klog(const char *fmt, ...) {}
bool usb_network_register(const usb_network_t *d) { driver = d; return true; }

static bool control(usb_device_t *d, usb_setup_t r, void *data)
{
    uint8_t *p = data;
    if (r.request == 6) {
        if (r.value == 0x100) {
            assert(r.length == 18);
            p[0] = 18;
            p[1] = p[17] = 1;
        } else if (r.value == 0x200) {
            assert(r.length == 9 || r.length == sizeof(config));
            memcpy(p, config, r.length);
        } else if (r.value == 0x300) {
            assert(r.length == 4);
            memcpy(p, "\4\3\11\4", 4);
        } else {
            assert(r.value == 0x307 && r.index == 0x409 && r.length == 26);
            p[0] = 26;
            p[1] = 3;
            for (unsigned i = 0; i < 12; i++) {
                p[2*i + 2] = station_id[i];
                p[2*i + 3] = 0;
            }
        }
    } else if (r.request == 9) {
        configured = r.value;
        alternate = 0;
    } else if (r.request == 11) {
        assert(configured == 3 && r.index == 4);
        alternate = r.value;
    } else {
        assert(r.type == 0x21 && r.request == 0x43 && r.index == 2 && alternate == 2);
        if (stall)
            return false;
        filter = r.value;
    }
    return true;
}

static bool configure(usb_device_t *d)
{
    return d->in.number == 3 && d->out.number == 4;
}

int main(void)
{
    const usb_ops_t ops = {.control = control, .configure = configure};
    usb_device_t d = {.ops = &ops, .speed = 1};
    assert(ciel_module.init() && driver);
    for (unsigned n = 0; n < sizeof(config); n++)
        assert(!parse(&(ecm_t){0}, config, n, 64));
    config[22] = 3; /* union points to a missing interface */
    assert(!driver->probe(&d) && !link);
    config[22] = 4;
    config[61] = 0;
    assert(!driver->probe(&d) && !link);
    config[61] = 7;
    station_id = "01ee12345678";
    assert(!driver->probe(&d) && !link);
    station_id = "02ee1234567Z";
    assert(!driver->probe(&d) && !link);
    station_id = "0254ABCDef12";
    stall = true;
    assert(!driver->probe(&d) && !configured && !link);
    stall = false;
    assert(driver->probe(&d) && link && filter == 0x1c);
    assert(!memcmp(link->mac(), "\x02\x54\xab\xcd\xef\x12", 6));
    assert(!driver->probe(&d));
    driver->remove();
    assert(!link && !available());
    puts("CDC ECM: union, truncation, MAC, alternate setting, filter stall and detach: OK");
}
