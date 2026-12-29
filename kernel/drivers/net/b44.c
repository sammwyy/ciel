/* BCM4401-B0, Broadcom 440X-PG02-R sections 3, 5, 6 and 7.
 * PCI client mode, internal PHY, one buffer per frame. */
#include "pci_dma.h"
#include <arch/io.h>
#include <arch/platform.h>
#include <ciel/device/driver.h>
#include <ciel/lib/string.h>
#include <ciel/mm/dma.h>
#include <ciel/net/ethernet.h>
#include <ciel/net/wifi.h>

enum {
    DEV = 0, STATUS = 0x20, MASK = 0x24, DMA_ERRORS = 0xdc00,
    TX_CTL = 0x200, TX_ADDR = 0x204, TX_PTR = 0x208, TX_STATUS = 0x20c,
    RX_CTL = 0x210, RX_ADDR = 0x214, RX_PTR = 0x218, RX_STATUS = 0x21c,
    RX_CFG = 0x400, RX_MAX = 0x404, TX_MAX = 0x408, MDC = 0x410, MDIO = 0x414,
    MII_MASK = 0x418, MII_STATUS = 0x41c, CAM_LO = 0x420, CAM_HI = 0x424,
    CAM = 0x428, MAC = 0x42c, TX_CFG = 0x430, STATE = 0xf98, HIGH = 0xf9c,
    CORE = 0xffc, SPROM = 0x1000, PCI_DMA = 0x40000000, EOT = 1 << 28,
    RX = 8, TX = 4, BUFFER = 2048, OFFSET = 30
};

typedef struct { uint32_t control, address; } descriptor_t;
typedef struct {
    descriptor_t in[RX];
    descriptor_t out[TX] __attribute__((aligned(PAGE_SIZE)));
    uint8_t input[RX][BUFFER], output[TX][BUFFER];
} rings_t;

static volatile uint32_t *regs;
static dma_buffer_t memory;
static rings_t *rings;
static unsigned rx, tx, phy;
static uint8_t mac[6];
static uint64_t next_poll;
static bool linked, fault;

#ifdef CIEL_HOST
static unsigned read_reg(unsigned offset);
static void write_reg(unsigned offset, unsigned value);
#else
static unsigned read_reg(unsigned offset) { return regs[offset / 4]; }
static void write_reg(unsigned offset, unsigned value) { regs[offset / 4] = value; }
#endif

static bool wait_bits(unsigned reg, unsigned mask, unsigned expected)
{
    for (unsigned i = 0; i < 10000; i++) {
        unsigned value = read_reg(reg);
        if (value == UINT32_MAX)
            break;
        if ((value & mask) == expected)
            return true;
        io_wait();
    }
    return false;
}

static bool stop(void)
{
    write_reg(MASK, 0);
    if (!wait_bits(MAC, 4, 0))
        return false;
    write_reg(MAC, 2);
    bool idle = wait_bits(MAC, 3, 0);
    write_reg(TX_CTL, 0);
    write_reg(RX_CTL, 0);
    return idle && wait_bits(TX_STATUS, 0xf000, 0) && wait_bits(RX_STATUS, 0xf000, 0);
}

static void state(unsigned value)
{
    write_reg(STATE, value);
    read_reg(STATE);
    timer_sleep(2); /* allow at least 1 us even across a timer tick */
}

static bool reset(void)
{
    unsigned s = read_reg(STATE);
    if (s == UINT32_MAX)
        return false;
    if ((s & 0x10001) == 0x10000) {
        if (!stop())
            return false;
        write_reg(STATE, 0x10002);
        if (!wait_bits(STATE, 2, 2) || !wait_bits(HIGH, 4, 0))
            return false;
        state(0x30003);
        state(3);
    }
    state(0x30001);
    state(0x30000);
    state(0x10000);
    return wait_bits(STATE, 0x10003, 0x10000);
}

static unsigned mii(unsigned index)
{
    write_reg(MII_STATUS, 1);
    write_reg(MDIO, 0x60020000 | (phy << 23) | (index << 18));
    if (!wait_bits(MII_STATUS, 1, 1))
        return 0xffff;
    return read_reg(MDIO) & 0xffff;
}

static bool transceiver(void)
{
    unsigned dev = read_reg(DEV);
    if (dev == UINT32_MAX || !(dev & 0x400))
        return false;
    if (dev & 0x8000) {
        write_reg(DEV, dev & ~0x8000u);
        timer_sleep(2);
    }
    write_reg(MII_MASK, 0);
    write_reg(MDC, 0x80 | 50);
    /* Both PHY ID low values in the guide (61e0h and 6000h) have
     * the same OUI. The model and stepping are not part of the OUI. */
    for (phy = 0; phy < 32; phy++)
        if (mii(2) == 0x0040 && (mii(3) & 0xfc00) == 0x6000) {
            unsigned control = mii(0);
            return (control & 0xdc00) == 0x1000; /* active auto-negotiation */
        }
    return false;
}

static bool filter(void)
{
    write_reg(RX_CFG, 2); /* broadcast, CAM unicast and multicast */
    write_reg(RX_MAX, 1518);
    write_reg(TX_MAX, 1518);
    write_reg(CAM, 0);
    write_reg(CAM_LO, ((unsigned)mac[2] << 24) | (mac[3] << 16) | (mac[4] << 8) | mac[5]);
    write_reg(CAM_HI, 0x10000 | (mac[0] << 8) | mac[1]);
    write_reg(CAM, 8);
    if (!wait_bits(CAM, 0x80000000u, 0))
        return false;
    write_reg(CAM, 1);
    return true;
}

static bool start_dma(void)
{
    dma_zero(&memory);
    unsigned base = PCI_DMA + memory.phys;
    rx = tx = 0;
    for (unsigned i = 0; i < RX; i++) {
        rings->in[i].control = BUFFER | (i == RX - 1 ? EOT : 0);
        rings->in[i].address = base + (rings->input[i] - (uint8_t *)rings);
    }
    for (unsigned i = 0; i < TX; i++)
        rings->out[i].address = base + (rings->output[i] - (uint8_t *)rings);
    /* Enable before setting table addresses. Keep one entry unposted
     * so equal producer and consumer byte offsets always mean empty. */
    write_reg(RX_CTL, (OFFSET << 1) | 1);
    write_reg(RX_ADDR, base);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    write_reg(RX_PTR, (RX - 1) * sizeof(descriptor_t));
    write_reg(TX_CTL, 1);
    write_reg(TX_ADDR, base + __builtin_offsetof(rings_t, out));
    write_reg(MAC, 1);
    return wait_bits(MAC, 1, 1);
}

static bool service(void)
{
    uint64_t now = timer_ticks();
    unsigned errors = read_reg(STATUS);
    if (errors == UINT32_MAX)
        return false;
    if (errors & DMA_ERRORS)
        fault = true;
    if (now < next_poll)
        return !fault && linked;
    next_poll = now + 1000;
    linked = false;
    if (fault) {
        if (!stop() || !start_dma())
            return false;
        fault = false;
    }
    mii(1); /* link loss latches low */
    unsigned status = mii(1);
    if (status == 0xffff || (status & 0x24) != 0x24)
        return false;
    unsigned local = mii(4), peer = mii(5), modes = local & peer;
    if (local == 0xffff || peer == 0xffff || !(modes & 0x1e0))
        return false;
    unsigned full = (modes & 0x100) || (!(modes & 0x80) && (modes & 0x40));
    if ((read_reg(TX_CFG) & 1) != full) {
        write_reg(MAC, 2);
        if (!wait_bits(MAC, 3, 0)) {
            fault = true;
            return false;
        }
        write_reg(TX_CFG, full);
        write_reg(MAC, 1);
        if (!wait_bits(MAC, 1, 1)) {
            fault = true;
            return false;
        }
    }
    linked = true;
    return true;
}

static bool ready(void) { return rings != NULL; }
static const uint8_t *address(void) { return mac; }

static bool send(const void *data, size_t length)
{
    if (!data || length < 14 || length > 1514 || !service())
        return false;
    unsigned next = (tx + 1) % TX, pos = read_reg(TX_STATUS);
    if ((pos & 0xf0000) || (pos & 0xfff) >= sizeof(rings->out) || (pos & 7)) {
        fault = true;
        return false;
    }
    if (next * sizeof(descriptor_t) == (pos & 0xfff))
        return false;
    memcpy(rings->output[tx], data, length);
    rings->out[tx].control = 0xc0000000u | (tx == TX - 1 ? EOT : 0) | length;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    tx = next;
    write_reg(TX_PTR, tx * sizeof(descriptor_t));
    return true;
}

static size_t receive(void *data, size_t capacity)
{
    if (!service())
        return 0;
    unsigned pos = read_reg(RX_STATUS);
    if ((pos & 0xf0000) || (pos & 0xfff) >= sizeof(rings->in) || (pos & 7)) {
        fault = true;
        return 0;
    }
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    while (rx * sizeof(descriptor_t) != (pos & 0xfff)) {
        uint8_t *p = rings->input[rx];
        unsigned len = p[0] | p[1] << 8;
        bool valid = !(p[2] & 31) && len >= 18 && len <= 1518 && data && len - 4 <= capacity;
        if (valid)
            memcpy(data, p + OFFSET, len - 4);
        memset(p, 0, 8);
        __atomic_thread_fence(__ATOMIC_RELEASE);
        write_reg(RX_PTR, rx * sizeof(descriptor_t));
        rx = (rx + 1) % RX;
        if (valid)
            return len - 4;
    }
    return 0;
}

static bool match(const kernel_device_t *d)
{
    const pci_device_t *p = d->bus_data;
    return p->vendor_id == 0x14e4 && p->device_id == 0x170c && p->revision == 2 &&
           p->class_code == 2 && !p->subclass && !p->prog_if;
}

static void detach(kernel_device_t *d)
{
    ethernet_attach(NULL);
    rings = NULL;
    stop();
    retire_rings(d->bus_data, &memory);
}

static bool probe(kernel_device_t *d)
{
    static const ethernet_backend_t backend = {ready, address, send, receive};
    const pci_device_t *p = d->bus_data;
    if (ethernet_available() || wifi_present() || memory.virt ||
        pci_config_read32(p->bus, p->slot, p->func, 0x80) != 0x18000000 ||
        (pci_config_read32(p->bus, p->slot, p->func, 0x88) & 4))
        return false;
    regs = pci_mmio(p, 0, 8192);
    if (!regs || (read_reg(CORE) & ~15u) != 0x42438060)
        goto restore;
    /* SPROM bytes 78..83 are three network-order words (table 171). */
    volatile uint16_t *rom = (volatile uint16_t *)(regs + SPROM / 4);
    if (rom[4] != p->device_id)
        goto restore;
    for (unsigned i = 0; i < 3; i++) {
        unsigned word = rom[39 + i];
        mac[i * 2] = word >> 8;
        mac[i * 2 + 1] = word;
    }
    if ((mac[0] & 1) || !memcmp(mac, "\0\0\0\0\0", 6) ||
        !dma_alloc(&memory, sizeof(rings_t)))
        goto restore;
    if (memory.phys > 0x40000000 - sizeof(rings_t) || !reset() || !transceiver() ||
        !filter() || !pci_enable_bus_master(p)) {
        dma_free(&memory);
        goto restore;
    }
    rings = memory.virt;
    if (!start_dma()) {
        rings = NULL;
        stop();
        retire_rings(p, &memory);
        return false;
    }
    next_poll = 0;
    fault = false;
    service();
    ethernet_attach(&backend);
    klog("[b44 ] BCM4401-B0, PHY %u\n", phy);
    return true;
restore:
    pci_config_write16(p->bus, p->slot, p->func, 4, p->command);
    return false;
}

static kernel_driver_t driver = {
    .name = "b44", .bus = DEVICE_BUS_PCI, .match = match, .probe = probe, .remove = detach
};
DEVICE_MODULE(driver, INIT_FALLBACK);
