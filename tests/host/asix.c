#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ciel/types.h>

#define CIEL_IO_H
static bool irq_save(void) { return true; }
static void irq_restore(bool saved) { assert(saved); }
#include "../../kernel/drivers/net/asix.c"

static const usb_network_t *driver;
static const ethernet_backend_t *link;
static uint64_t ticks, powered;
static unsigned configured, reset, writes, filters, mode, allocations, burst_size, sent;
static uint8_t chip = 0x10, revision = 1, burst[2048];
static bool soft, grant = true, fail;
static uint16_t phy[6] = {0, 0, 0x003b, 0x1861};
static uint8_t config[] = {
    9, 2, 39, 0, 1, 1, 4, 160, 125, 9, 4, 0, 0, 3, 255, 255, 0, 7,
    7, 5, 0x81, 3, 8, 0, 11, 7, 5, 0x82, 2, 0, 2, 0, 7, 5, 3, 2, 0, 2, 0
};

bool usb_network_bind(const usb_network_t *d) { driver = d; return true; }
bool ethernet_available(void) { return link && link->available(); }
void ethernet_attach(const ethernet_backend_t *b) { link = b; }
bool wifi_present(void) { return false; }
void klog(const char *fmt, ...) {}
uint64_t timer_ticks(void) { return ticks; }
void timer_sleep(uint32_t ms) { ticks += ms; }
void *kmalloc(size_t n) { allocations++; return malloc(n); }
void kfree(void *p) { assert(allocations); allocations--; free(p); }

static bool configure(usb_device_t *d)
{
    return d->in.number == 2 && d->out.number == 3 && d->in.packet == 512 && d->out.packet == 512;
}

static bool control(usb_device_t *d, usb_setup_t r, void *data)
{
    if (r.type == 0x80 && r.request == 6) {
        if (r.value == 0x100) {
            uint8_t id[] = {18, 1, 0, 2, 255, 255, 0, 64, 0x95, 11, 0x20, 0x77, revision, 0, 1, 2, 3, 1};
            assert(r.length == sizeof(id));
            memcpy(data, id, sizeof(id));
        } else {
            assert(r.value == 0x200 && (r.length == 9 || r.length == sizeof(config)));
            memcpy(data, config, r.length);
        }
        return true;
    }
    if (!r.type && r.request == 9) {
        configured = r.value;
        return true;
    }
    assert(configured == 1 && r.type == (r.request == 7 || r.request == 9 ||
           r.request == 0x13 || r.request == 0x19 ? 0xc0 : 0x40));
    if (r.type == 0x40)
        writes++;
    switch (r.request) {
    case 9: *(uint8_t *)data = chip | (soft && grant); break;
    case 0x19: memcpy(data, "\xe0\x10", 2); break;
    case 0x13: memcpy(data, "\x02\x55\x11\x33\xaa\xcc", 6); break;
    case 0x10: filters = r.value; break;
    case 0x22: assert(r.value == 0x11); break;
    case 0x20:
        if (!r.value) {
            assert(reset == 0x40);
            powered = ticks;
        } else if (r.value == 0x28)
            assert(!reset && ticks - powered >= 160);
        reset = r.value;
        break;
    case 6: assert(!soft && reset == 0x28); soft = true; break;
    case 10: assert(soft); soft = false; break;
    case 7:
    case 8:
        assert(soft && grant && r.index < 6 && r.value == 16 && r.length == 2);
        if (fail)
            return false;
        if (r.request == 7)
            memcpy(data, phy + r.index, 2);
        else
            memcpy(phy + r.index, data, 2);
        break;
    case 0x1b: mode = r.value; break;
    default: assert(false);
    }
    return true;
}

static int transfer(usb_device_t *d, void *data, size_t n, bool in)
{
    if (in) {
        assert(n == 2048);
        unsigned size = burst_size;
        memcpy(data, burst, size);
        burst_size = 0;
        return size;
    }
    assert(n == 516 && !memcmp(data, "\xfc\x01\x03\xfe", 4));
    assert(!memcmp((uint8_t *)data + 512, "\0\0\xff\xff", 4));
    if (sent)
        return 0;
    sent++;
    return n;
}

int main(void)
{
    const usb_ops_t ops = {.control = control, .configure = configure, .frame = transfer};
    usb_device_t d = {.ops = &ops, .speed = 3};
    assert(ciel_module.init() && driver->device_class == 255);
    revision = 2;
    assert(!driver->probe(&d));
    revision = 1;
    config[27] = 0x02;
    assert(!driver->probe(&d));
    config[27] = 0x82;
    chip = 0x20;
    assert(!driver->probe(&d) && !writes && !configured && !allocations);
    chip = 0x10;
    grant = false;
    assert(!driver->probe(&d) && !soft && !allocations);
    grant = true;
    fail = true;
    assert(!driver->probe(&d) && !soft && !configured && !allocations);
    fail = false;
    assert(driver->probe(&d) && !soft && phy[4] == 0x1e1 && phy[0] == 0x1200);
    assert(driver->service() == 0 && !ethernet_available());
    phy[1] = 0x24;
    phy[5] = 0x141;
    ticks += 500;
    assert(driver->service() == 1 && ethernet_available() && filters == 0x8a && mode == 0x306);
    uint8_t frame[1514] = {0};
    assert(!link->send(frame, 1515) && link->send(frame, 508) && !link->send(frame, 508));
    memcpy(burst, "\x0f\0\xf0\xff\x11", 5);
    memcpy(burst + 20, "\x10\0\xef\xff\x22", 5);
    burst_size = 40;
    assert(link->receive(frame, 1514) == 15 && frame[0] == 0x11);
    assert(link->receive(frame, 1514) == 16 && frame[0] == 0x22);
    burst_size = 18;
    assert(!link->receive(frame, 1514));
    burst[2] ^= 1;
    burst_size = 40;
    assert(!link->receive(frame, 1514) && !link->receive(frame, 1514));
    phy[1] = 0;
    ticks += 500;
    assert(driver->service() == 1 && !filters && !link->send(frame, 508));
    phy[1] = 0x24;
    phy[5] = 0x21;
    ticks += 500;
    assert(driver->service() == 1 && mode == 0x104);
    fail = true;
    ticks += 500;
    assert(driver->service() < 0 && !soft);
    driver->remove();
    assert(!link && !allocations && !adapter && sent);
    puts("AX88772A: revision, MII arbitration, carrier, burst framing and pending TX detach: OK");
}
