/* VIA VT6102 and VT6105: port I/O, software MII polling and single-buffer
 * descriptors. The VT6105M multi-queue controller is not selected here. */
#include "pci_dma.h"
#include <arch/io.h>
#include <arch/platform.h>
#include <ciel/device/driver.h>
#include <ciel/lib/string.h>
#include <ciel/mm/dma.h>
#include <ciel/net/ethernet.h>
#include <ciel/net/wifi.h>

enum {
    RCR = 6, TCR = 7, CR0 = 8, CR1 = 9, ISR = 12, IMR = 14,
    RX_BASE = 0x18, TX_BASE = 0x1c, PHY = 0x6c, MII = 0x70, REG = 0x71, DATA = 0x72,
    RESET = 0x80, DUPLEX = 4, START = 2, STOP = 4, RX_ON = 8, TX_ON = 16,
    TX_POLL = 32, RX_POLL = 64, RUN = START | RX_ON | TX_ON,
    OWN = 1u << 31, SINGLE = 0x00600000, RX_OK = 0x8000, FIRST_LAST = 0x300,
    RX = 8, TX = 4, BUFFER = 1536
};

typedef struct {
    uint32_t status, control, address, next;
} descriptor_t;

typedef struct {
    descriptor_t in[RX], out[TX];
    uint8_t input[RX][BUFFER], output[TX][BUFFER];
} rings_t;

static uint16_t io;
static uint8_t mac[6];
static dma_buffer_t memory;
static rings_t *rings;
static unsigned rx, tx, mode;
static uint64_t next_poll;

static bool wait_bits(unsigned offset, unsigned mask, unsigned value)
{
    for (unsigned i = 0; i < 10000; i++) {
        if ((inb(io + offset) & mask) == value)
            return true;
        io_wait();
    }
    return false;
}

static bool phy_read(unsigned reg, uint16_t *value)
{
    outb(io + REG, reg);
    outb(io + MII, 0x40);
    if (!wait_bits(MII, 0x40, 0))
        return false;
    *value = inw(io + DATA);
    return *value != 0xffff;
}

static unsigned negotiated(void)
{
    uint16_t status, local, remote;
    if (!phy_read(1, &status) || !phy_read(1, &status) || !(status & 4))
        return 0;
    if (!(status & 32))
        return (inb(io + 0x6d) & 1) ? 0x20 : 0x80; /* parallel detection */
    if (!phy_read(4, &local) || !phy_read(5, &remote))
        return 0;
    for (unsigned bit = 0x100; bit >= 0x20; bit >>= 1)
        if (local & remote & bit)
            return bit;
    return 0;
}

static void link_update(void)
{
    uint64_t now = timer_ticks();
    if (now < next_poll)
        return;
    next_poll = now + 1000;
    unsigned speed = negotiated();
    if (speed == mode)
        return;
    mode = speed;
    if (!mode) {
        klog("[via ] link down\n");
        return;
    }
    bool full = mode & 0x140;
    outb(io + CR1, full ? DUPLEX : 0);
    klog("[via ] %u Mbps %s duplex\n", mode >= 0x80 ? 100 : 10, full ? "full" : "half");
}

static bool ready(void) { return rings != NULL; }
static const uint8_t *address(void) { return mac; }

static bool send(const void *data, size_t length)
{
    link_update();
    if (!data || !length || length > 1518 || !mode)
        return false;
    descriptor_t *d = &rings->out[tx];
    if (__atomic_load_n(&d->status, __ATOMIC_ACQUIRE) & OWN)
        return false;
    memcpy(rings->output[tx], data, length);
    if (length < 60)
        memset(rings->output[tx] + length, 0, 60 - length);
    d->control = SINGLE | MAX(60u, length);
    __atomic_store_n(&d->status, OWN, __ATOMIC_RELEASE);
    tx = (tx + 1) % TX;
    outb(io + CR0, RUN | TX_POLL);
    return true;
}

static size_t receive(void *data, size_t capacity)
{
    link_update();
    for (unsigned i = 0; i < RX; i++) {
        descriptor_t *d = &rings->in[rx];
        uint32_t status = __atomic_load_n(&d->status, __ATOMIC_ACQUIRE);
        if (status & OWN)
            break;
        unsigned n = status >> 16;
        /* The reported length includes the four-byte wire FCS. */
        bool ok = (status & (RX_OK | FIRST_LAST | 0xff)) == (RX_OK | FIRST_LAST) &&
                  data && n >= 18 && n <= 1522 && n - 4 <= capacity;
        if (ok)
            memcpy(data, rings->input[rx], n - 4);
        __atomic_store_n(&d->status, OWN, __ATOMIC_RELEASE);
        rx = (rx + 1) % RX;
        outb(io + CR0, RUN | RX_POLL);
        if (ok)
            return n - 4;
    }
    return 0;
}

static bool match(const kernel_device_t *d)
{
    const pci_device_t *p = d->bus_data;
    return p->vendor_id == 0x1106 && p->class_code == 2 && !p->subclass &&
           ((p->device_id == 0x3065 && p->revision == 0x40) ||
            (p->device_id == 0x3106 && p->revision == 0x95));
}

static void detach(kernel_device_t *d)
{
    ethernet_attach(NULL);
    rings = NULL;
    outb(io + CR0, STOP);
    outb(io + CR1, RESET);
    wait_bits(CR1, RESET, 0);
    retire_rings(d->bus_data, &memory);
}

static bool probe(kernel_device_t *d)
{
    static const ethernet_backend_t backend = {ready, address, send, receive};
    const pci_device_t *p = d->bus_data;
    if (ethernet_available() || wifi_present() || memory.virt)
        return false;
    io = pci_io_bar(p, 0, 256);
    if (!io || (io & 255))
        goto fail;
    outw(io + IMR, 0);
    outb(io + CR0, STOP);
    outb(io + CR1, RESET);
    if (!wait_bits(CR1, RESET, 0))
        goto fail;
    outw(io + IMR, 0);
    outw(io + ISR, 0xffff);
    for (unsigned i = 0; i < 6; i++)
        mac[i] = inb(io + i);
    if ((mac[0] & 1) || !memcmp(mac, "\0\0\0\0\0", 6))
        goto fail;
    outb(io + MII, 0);
    uint16_t status;
    if (!wait_bits(REG, 0x80, 0x80) || !phy_read(1, &status) || !status ||
        !dma_alloc(&memory, sizeof(rings_t)))
        goto fail;
    dma_zero(&memory);
    rings_t *r = memory.virt;
    unsigned base = memory.phys, output = base + RX * sizeof(descriptor_t);
    for (unsigned i = 0; i < RX; i++) {
        r->in[i].address = base + (r->input[i] - (uint8_t *)r);
        r->in[i].next = base + ((i + 1) % RX) * sizeof(descriptor_t);
        r->in[i].control = BUFFER;
        r->in[i].status = OWN;
    }
    for (unsigned i = 0; i < TX; i++) {
        r->out[i].address = base + (r->output[i] - (uint8_t *)r);
        r->out[i].next = output + ((i + 1) % TX) * sizeof(descriptor_t);
    }
    if (!pci_enable_bus_master(p))
        goto fail;
    outb(io + RCR, 8); /* individual and broadcast */
    outb(io + TCR, 0x80);
    outb(io + CR1, 0);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    outl(io + RX_BASE, base);
    outl(io + TX_BASE, output);
    rx = tx = mode = next_poll = 0;
    link_update();
    outb(io + CR0, RUN | RX_POLL);
    rings = r;
    ethernet_attach(&backend);
    klog("[via ] Rhine %04x rev %02x, PHY %u\n", p->device_id, p->revision, inb(io + PHY) & 31);
    return true;
fail:
    dma_free(&memory);
    pci_config_write16(p->bus, p->slot, p->func, 4, p->command);
    return false;
}

static kernel_driver_t driver = {
    .name = "rhine", .bus = DEVICE_BUS_PCI, .match = match, .probe = probe, .remove = detach
};
DEVICE_MODULE(driver, INIT_FALLBACK);
