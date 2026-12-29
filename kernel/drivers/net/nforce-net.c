/* CK8S and CK804 integrated Ethernet. These functions advertise PCI
 * class 0680, not 0200. Use only a firmware-configured copper PHY. */
#include "pci_dma.h"
#include <arch/io.h>
#include <arch/platform.h>
#include <ciel/device/driver.h>
#include <ciel/lib/string.h>
#include <ciel/net/ethernet.h>
#include <ciel/net/wifi.h>

enum {
    IRQ = 0, MASK = 4, SETUP = 8, MISC = 0x80, TX_CTL = 0x84, TX_STATE = 0x88,
    FILTER = 0x8c, LIMIT = 0x90, RX_CTL = 0x94, RX_STATE = 0x98, SLOT = 0x9c,
    TX_DELAY = 0xa0, RX_DELAY = 0xa4, MAC0 = 0xa8, MAC1 = 0xac, IFACE = 0xc0,
    TX_BASE = 0x100, RX_BASE = 0x104, SIZES = 0x108, POLL = 0x10c, SPEED = 0x110,
    READY = 0x130, WATERMARK = 0x13c, ENGINE = 0x144, TX_HIGH = 0x148, RX_HIGH = 0x14c,
    MII_STATUS = 0x180, MII_MASK = 0x184, ADAPTER = 0x188, MII_SPEED = 0x18c,
    MII = 0x190, DATA = 0x194, WAKE = 0x200, POWER = 0x26c, VLAN = 0x300,
    ORDERED = 0x8000, BUSY = 0x8000, OWN = 1u << 31, VALID = 1u << 29,
    RX = 128, TX = 64, INPUTS = 8, OUTPUTS = 4, BUFFER = 1536,
    V2 = 0x2100, V3 = 0xc02200
};

static volatile uint32_t *regs;
static dma_buffer_t memory;
static uint32_t saved_mac[2], saved_poll;
static uint8_t mac[6];
static unsigned format, phy, speed, rx, tx, pending;
static uint64_t due, progress;
static bool fault;

#ifdef CIEL_HOST
static unsigned read_reg(unsigned offset);
static void write_reg(unsigned offset, unsigned value);
#else
static unsigned read_reg(unsigned offset) { return regs[offset / 4]; }
static void write_reg(unsigned offset, unsigned value) { regs[offset / 4] = value; }
#endif

static bool wait_bits(unsigned offset, unsigned mask, unsigned expected)
{
    for (unsigned i = 0; i < 10000; i++) {
        unsigned value = read_reg(offset);
        if (value == UINT32_MAX)
            return false;
        if ((value & mask) == expected)
            return true;
        io_wait();
    }
    return false;
}

static unsigned mii(unsigned reg)
{
    if (read_reg(MII) & BUSY)
        return 0xffff;
    write_reg(MII_STATUS, 0xf);
    write_reg(MII, (phy << 5) | reg);
    if (!wait_bits(MII, BUSY, 0) || (read_reg(MII_STATUS) & 1))
        return 0xffff;
    return read_reg(DATA) & 0xffff;
}

static bool identify(void)
{
    saved_poll = read_reg(POLL);
    saved_mac[0] = read_reg(MAC0);
    saved_mac[1] = read_reg(MAC1);
    for (unsigned i = 0; i < 6; i++)
        mac[saved_poll & ORDERED ? i : 5 - i] = saved_mac[i / 4] >> (8 * (i % 4));
    if (saved_poll == UINT32_MAX || (mac[0] & 1) || !memcmp(mac, "\0\0\0\0\0", 6) ||
        !wait_bits(MII, BUSY, 0))
        return false;
    for (phy = 0; phy < 32; phy++) {
        unsigned id = mii(2);
        if (read_reg(MII) & BUSY)
            return false;
        if (id && id != 0xffff) {
            unsigned model = mii(3);
            return model && model != 0xffff && (mii(0) & 0xdc00) == 0x1000;
        }
    }
    return false;
}

/* The descriptor page holds full-size rings. Rotate only eight RX and
 * four TX buffers through them; OWN is always the last word published. */
static uint32_t *flags(unsigned index)
{
    unsigned words = format == V3 ? 4 : 2;
    return (uint32_t *)memory.virt + (index + 1) * words - 1;
}

static void post(unsigned index, unsigned buffer, uint32_t status)
{
    uint32_t *end = flags(index);
    end[format == V3 ? -2 : -1] = memory.phys + PAGE_SIZE + buffer * BUFFER;
    __atomic_store_n(end, OWN | status, __ATOMIC_RELEASE);
}

static bool stop(void)
{
    write_reg(MASK, 0);
    write_reg(TX_CTL, 0);
    write_reg(RX_CTL, 0);
    return wait_bits(TX_STATE, 1, 0) && wait_bits(RX_STATE, 1, 0);
}

static bool reset(void)
{
    if (!stop())
        return false;
    write_reg(ADAPTER, 0);
    write_reg(ENGINE, format | 0x14);
    read_reg(ENGINE);
    timer_sleep(2);
    write_reg(ENGINE, format | 4);
    if (!wait_bits(ENGINE, 0x310, format & 0x300))
        return false;
    dma_zero(&memory);
    rx = tx = pending = speed = 0;
    for (unsigned i = 0; i < INPUTS; i++)
        post(i, i, BUFFER);
    write_reg(SETUP, 0);
    write_reg(VLAN, 0);
    if (format == V3) {
        write_reg(TX_HIGH, 0);
        write_reg(RX_HIGH, 0);
    }
    write_reg(RX_BASE, memory.phys);
    write_reg(TX_BASE, memory.phys + RX * (format == V3 ? 16 : 8));
    write_reg(SIZES, ((RX - 1) << 16) | (TX - 1));
    write_reg(WATERMARK, 0x1e08000);
    write_reg(ENGINE, format);
    read_reg(ENGINE);
    write_reg(ENGINE, format | 2);
    if (!wait_bits(READY, OWN, OWN))
        return false;
    write_reg(IRQ, 0x83ff);
    write_reg(MII_MASK, 0);
    write_reg(LIMIT, BUFFER);
    write_reg(RX_DELAY, 0x16);
    write_reg(SETUP, 3);
    write_reg(ADAPTER, (phy << 24) | 0x140000);
    write_reg(MII_SPEED, 0x105);
    write_reg(WAKE, 0);
    write_reg(POWER, read_reg(POWER) | 0x8000);
    read_reg(POWER);
    timer_sleep(2);
    write_reg(POWER, read_reg(POWER) | 0x100);
    write_reg(0xb0, 1);
    write_reg(0xb4, 0);
    write_reg(0xb8, 0xffffffff);
    write_reg(0xbc, 0xffff);
    write_reg(FILTER, 0x7f0020);
    return true;
}

static unsigned negotiated(void)
{
    if (!wait_bits(MII, BUSY, 0) || mii(1) == 0xffff)
        return 0;
    unsigned status = mii(1);
    if (status == 0xffff || (status & 0x24) != 0x24)
        return 0;
    if (status & 0x100) {
        unsigned local = mii(9), peer = mii(10);
        if (local == 0xffff || peer == 0xffff)
            return 0;
        if ((local & 0x200) && (peer & 0x800))
            return 1000;
        if ((local & 0x100) && (peer & 0x400))
            return 0;
    }
    unsigned local = mii(4), peer = mii(5), modes = local & peer;
    if (local == 0xffff || peer == 0xffff)
        return 0;
    if (modes & 0x100)
        return 100;
    return (modes & 0xc0) == 0x40 ? 10 : 0;
}

static void reap(void)
{
    while (pending) {
        unsigned index = RX + (tx + TX - pending) % TX;
        unsigned status = __atomic_load_n(flags(index), __ATOMIC_ACQUIRE);
        if (status & OWN)
            break;
        if (status & (1u << 30)) {
            fault = true;
            break;
        }
        pending--;
        progress = timer_ticks();
    }
}

static bool service(void)
{
    uint64_t now = timer_ticks();
    reap();
    if (now < due)
        return speed && !fault;
    due = now + 500;
    if (fault || (read_reg(IRQ) & 0x8200) || (pending && now - progress >= 2000)) {
        fault = !reset();
        if (fault)
            return false;
    }
    unsigned link = negotiated();
    if (speed == link)
        return speed != 0;
    if (!stop()) {
        fault = true;
        return false;
    }
    speed = link;
    if (!speed)
        return false;
    unsigned iface = read_reg(IFACE) & ~0x103u;
    bool gigabit = speed == 1000;
    write_reg(IFACE, iface | (gigabit ? 2 : speed == 100));
    write_reg(TX_DELAY, iface & 0x10000000 ? (gigabit ? 0x14050f : 0x16070f) : 0x15050f);
    write_reg(SLOT, (gigabit ? 0x8003ff00 : 0x80007f00) | mac[5]);
    write_reg(WATERMARK, gigabit ? 0xfe08000 : 0x1e08000);
    write_reg(MISC, 0x3b0f3c);
    write_reg(SPEED, 0x10000 | (gigabit ? 50 : speed == 100 ? 100 : 1000));
    write_reg(RX_CTL, 1);
    write_reg(TX_CTL, 1);
    fault = !wait_bits(RX_CTL, 1, 1) || !wait_bits(TX_CTL, 1, 1);
    return !fault;
}

static bool ready(void) { return regs != NULL; }
static const uint8_t *address(void) { return mac; }

static bool send(const void *data, size_t length)
{
    if (!data || length < 14 || length > 1514 || !service())
        return false;
    if (pending == OUTPUTS)
        return false;
    unsigned buffer = INPUTS + tx % OUTPUTS;
    uint8_t *out = (uint8_t *)memory.virt + PAGE_SIZE + buffer * BUFFER;
    memcpy(out, data, length);
    if (length < 60)
        memset(out + length, 0, 60 - length);
    post(RX + tx, buffer, VALID | (MAX(length, 60u) - 1));
    if (!pending++)
        progress = timer_ticks();
    tx = (tx + 1) % TX;
    write_reg(ENGINE, format | 1);
    return true;
}

static size_t receive(void *data, size_t capacity)
{
    if (!service())
        return 0;
    for (unsigned i = 0; i < INPUTS; i++) {
        unsigned status = __atomic_load_n(flags(rx), __ATOMIC_ACQUIRE);
        if (status & OWN)
            break;
        unsigned n = status & 0x3fff, buffer = rx % INPUTS;
        bool ok = (status & 0x63fc0000) == VALID && data && n >= 14 && n <= 1518 && n <= capacity;
        if (ok)
            memcpy(data, (uint8_t *)memory.virt + PAGE_SIZE + buffer * BUFFER, n);
        post((rx + INPUTS) % RX, buffer, BUFFER);
        rx = (rx + 1) % RX;
        if (ok)
            return n;
    }
    return 0;
}

static void detach(kernel_device_t *d)
{
    ethernet_attach(NULL);
    stop();
    write_reg(ADAPTER, 0);
    write_reg(MAC0, saved_mac[0]);
    write_reg(MAC1, saved_mac[1]);
    write_reg(POLL, saved_poll);
    retire_rings(d->bus_data, &memory);
    regs = NULL;
}

static bool match(const kernel_device_t *d)
{
    const pci_device_t *p = d->bus_data;
    return p->vendor_id == 0x10de && p->class_code == 6 && p->subclass == 0x80 &&
           !p->prog_if && !p->func && !(p->header_type & 0x7f) &&
           ((p->device_id == 0x00df && p->revision == 0xa2) ||
            (p->device_id == 0x0057 && p->revision == 0xa3));
}

static bool probe(kernel_device_t *d)
{
    static const ethernet_backend_t backend = {ready, address, send, receive};
    const pci_device_t *p = d->bus_data;
    if (ethernet_available() || wifi_present() || memory.virt)
        return false;
    format = p->device_id == 0x0057 ? V3 : V2;
    regs = pci_mmio(p, 0, PAGE_SIZE);
    if (!regs || ((uintptr_t)regs & (PAGE_SIZE - 1)) ||
        ((read_reg(TX_CTL) | read_reg(RX_CTL) | read_reg(TX_STATE) | read_reg(RX_STATE)) & 1) ||
        !identify() ||
        !dma_alloc(&memory, PAGE_SIZE + (INPUTS + OUTPUTS) * BUFFER)) {
        regs = NULL;
        pci_config_write16(p->bus, p->slot, p->func, 4, p->command);
        return false;
    }
    write_reg(MAC0, mac[0] | mac[1] << 8 | mac[2] << 16 | (unsigned)mac[3] << 24);
    write_reg(MAC1, mac[4] | mac[5] << 8);
    write_reg(POLL, ORDERED);
    if (!reset() || !pci_enable_bus_master(p)) {
        detach(d);
        return false;
    }
    fault = false;
    due = 0;
    service();
    if (fault) {
        detach(d);
        return false;
    }
    ethernet_attach(&backend);
    klog("[nfe ] %04x PHY %u, descriptor v%u\n", p->device_id, phy, format == V3 ? 3 : 2);
    return true;
}

static kernel_driver_t driver = {
    .name = "nforce-net", .bus = DEVICE_BUS_PCI, .match = match, .probe = probe, .remove = detach
};
DEVICE_MODULE(driver, INIT_FALLBACK);
