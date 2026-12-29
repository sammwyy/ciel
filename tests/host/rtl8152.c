#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ciel/types.h>

#define CIEL_IO_H
static bool irq_save(void) { return true; }
static void irq_restore(bool saved) { assert(saved); }
#include "../../kernel/drivers/net/rtl8152.c"

static const usb_network_t *driver;
static const ethernet_backend_t *link;
static uint8_t pla[65536], usb[65536];
static uint8_t descriptor[] = {18, 1, 16, 2, 0, 0, 0, 64, 0xda, 11, 0x52, 0x81, 0, 32, 1, 2, 3, 2};
static uint8_t config[] = {
    9, 2, 39, 0, 1, 1, 0, 160, 50, 9, 4, 0, 0, 3, 255, 255, 0, 0,
    7, 5, 129, 2, 0, 2, 0, 7, 5, 2, 2, 0, 2, 0, 7, 5, 131, 3, 2, 0, 8
};
static unsigned ticks, allocations, writes, configured, transferred, received;
static bool stalled, lost, failed, busy;

bool usb_network_bind(const usb_network_t *d) { driver = d; return true; }
bool ethernet_available(void) { return link && link->available(); }
void ethernet_attach(const ethernet_backend_t *b) { link = b; }
bool wifi_present(void) { return false; }
void klog(const char *fmt, ...) {}
uint64_t timer_ticks(void) { return ticks; }
void timer_sleep(uint32_t ms) { ticks += ms; }
void *kmalloc(size_t n) { assert(n == 2048 && !allocations); allocations++; return malloc(n); }
void kfree(void *p) { if (p) { assert(allocations == 1); allocations--; free(p); } }

static bool connected(usb_device_t *d) { return !lost; }
static bool configure(usb_device_t *d)
{
    return d->in.number == 1 && d->out.number == 2 && d->in.packet == 512 && d->out.packet == 512;
}

static bool control(usb_device_t *d, usb_setup_t r, void *data)
{
    assert(!lost);
    if (r.type == 0x80 && r.request == 6) {
        assert(r.length == (r.value == 256 ? sizeof(descriptor) : sizeof(config)));
        memcpy(data, r.value == 256 ? descriptor : config, r.length);
        return true;
    }
    if (!r.type && r.request == 9) {
        configured = r.value;
        return true;
    }
    assert(configured == 1 && r.request == 5 && !(r.value & 3));
    uint8_t *bank = (r.index & 256) ? pla : usb;
    if (r.type == 0xc0) {
        assert(!(r.index & 255) && r.length == (r.value == 0xc000 ? 8 : 4));
        if (failed && r.value == 0xe908)
            return false;
        memcpy(data, bank + r.value, r.length);
    } else {
        assert(r.type == 0x40 && r.length == 4 && (r.index & 15) == ((r.index >> 4) & 15));
        writes++;
        for (unsigned i = 0; i < 4; i++)
            if (r.index & (1 << i))
                bank[r.value + i] = ((uint8_t *)data)[i];
        if (pla[0xe813] == 16 && !stalled)
            pla[0xe813] = 0;
    }
    return true;
}

static int frame(usb_device_t *d, void *data, size_t n, bool in)
{
    uint8_t *p = data;
    if (in) {
        assert(n == 2048);
        memset(p, 0, n);
        p[0] = received;
        p[1] = received >> 8;
        memset(p + 24, 0xab, 60);
        return transferred;
    }
    assert(n == 68 && !memcmp(p, "\x3c\0\0\xc0\0\0\0\0", 8) && p[67] == 0xab);
    return busy ? 0 : n;
}

int main(void)
{
    static const usb_ops_t ops = {
        .control = control, .frame = frame, .connected = connected, .configure = configure
    };
    usb_device_t d = {.speed = 3, .ops = &ops};
    assert(init() && driver->device_class == 255);
    descriptor[10] = 0x53;
    assert(!driver->probe(&d) && !configured);
    descriptor[10] = 0x52;
    config[20] = 0x82;
    assert(!driver->probe(&d) && !configured);
    config[20] = 0x81;
    pla[0xe613] = 0x4c;
    assert(!driver->probe(&d) && !configured && !writes);
    pla[0xe612] = 0x10;
    assert(!driver->probe(&d) && !configured && !writes);
    pla[0xc000] = 2;
    assert(!driver->probe(&d) && !configured && !allocations && ticks >= 200);
    pla[0xe84f] = 2;
    stalled = true;
    assert(!driver->probe(&d) && !configured && !allocations && !link);
    stalled = false;
    assert(driver->probe(&d) && link && !link->available());
    assert(pla[0xe613] == 0x4c && pla[0xe612] == 0x10 && pla[0xe610] == 0x80);
    assert(pla[0xe813] == 12 && pla[0xc010] == 10 && usb[0xd406] == 16);
    assert(pla[0xb401] == 0x12 && pla[0xb408] == 0xe1 && pla[0xb409] == 1);
    pla[0xe908] = 11;
    assert(driver->service() == 1 && link->available());
    uint8_t packet[60];
    transferred = 88;
    received = 65;
    assert(!link->receive(packet, 60));
    received = 64;
    assert(!link->receive(packet, 59));
    transferred = 160;
    assert(!link->receive(packet, 60));
    transferred = 88;
    assert(link->receive(packet, 60) == 60 && packet[59] == 0xab);
    assert(link->send(packet, 60));
    busy = true;
    assert(!link->send(packet, 60));
    ticks += 500;
    pla[0xe908] = 0;
    assert(driver->service() == 1 && !link->available());
    ticks += 500;
    pla[0xe908] = 6;
    assert(driver->service() == 1 && link->available());
    lost = true;
    driver->remove();
    assert(!allocations && !link);
    lost = false;
    pla[0xc005] = 0xfe;
    assert(driver->probe(&d) && link->mac()[5] == 0xfe);
    failed = true;
    assert(driver->service() < 0);
    driver->remove();
    assert(!link && !allocations && !configured);
    puts("RTL8152B: descriptor and silicon gates, OCP lanes, FIFO, framing, removal and replacement: OK");
}
