/* AMD PCnet-PCI (including VMware's vlance interface). Word port access
 * and SWSTYLE 2 are independent: the latter selects 32-bit DMA addresses. */
#include "pci_dma.h"
#include <arch/io.h>
#include <arch/platform.h>
#include <ciel/device/driver.h>
#include <ciel/lib/string.h>
#include <ciel/mm/dma.h>
#include <ciel/net/ethernet.h>
#include <ciel/net/wifi.h>

enum {
    RDP = 0x10, RAP = 0x12, RESET = 0x14, BDP = 0x16,
    INIT = 1, START = 2, STOP = 4, TX_DEMAND = 8, TX_RX_ON = 0x30,
    INIT_DONE = 0x100, MEMORY_ERROR = 0x800, ACK = 0x7f00,
    OWN = 0x8000, ERROR = 0x4000, SINGLE = 0x0300,
    RX_BITS = 3, TX_BITS = 2, RX_COUNT = 1 << RX_BITS, TX_COUNT = 1 << TX_BITS,
    BUFFER = 1536
};

typedef struct {
    uint32_t address;
    uint16_t count, status;
    uint32_t result, reserved;
} descriptor_t;

typedef struct {
    uint16_t mode, sizes;
    uint8_t mac[6], reserved[2], filter[8];
    uint32_t rx_base, tx_base, padding;
    descriptor_t rx[RX_COUNT], tx[TX_COUNT];
    uint8_t input[RX_COUNT][BUFFER], output[TX_COUNT][BUFFER];
} rings_t;

static uint16_t io;
static dma_buffer_t memory;
static rings_t *rings;
static unsigned rx, tx;

static void write_csr(unsigned reg, uint16_t data)
{
    outw(io + RAP, reg);
    outw(io + RDP, data);
}

static uint16_t status(void)
{
    outw(io + RAP, 0);
    return inw(io + RDP);
}

static bool ready(void) { return rings != NULL; }
static const uint8_t *address(void) { return rings->mac; }

static bool send(const void *data, size_t length)
{
    if (!data || !length || length > 1518)
        return false;
    descriptor_t *d = &rings->tx[tx];
    if (__atomic_load_n(&d->status, __ATOMIC_ACQUIRE) & OWN)
        return false;
    memcpy(rings->output[tx], data, length);
    if (length < 60)
        memset(rings->output[tx] + length, 0, 60 - length);
    d->count = -MAX(length, 60u);
    d->result = 0;
    __atomic_store_n(&d->status, OWN | SINGLE, __ATOMIC_RELEASE);
    tx = (tx + 1) % TX_COUNT;
    write_csr(0, TX_DEMAND | ACK);
    return true;
}

static void post(descriptor_t *d)
{
    d->count = -BUFFER;
    d->result = 0;
    __atomic_store_n(&d->status, OWN, __ATOMIC_RELEASE);
}

static size_t receive(void *data, size_t capacity)
{
    for (unsigned i = 0; i < RX_COUNT; i++) {
        descriptor_t *d = &rings->rx[rx];
        unsigned flags = __atomic_load_n(&d->status, __ATOMIC_ACQUIRE);
        if (flags & OWN)
            break;
        unsigned n = d->result & 0xfff;
        bool ok = (flags & (ERROR | SINGLE)) == SINGLE &&
                  n >= 18 && n <= 1522 && n - 4 <= capacity && data;
        if (ok)
            memcpy(data, rings->input[rx], n - 4); /* MCNT includes the FCS */
        post(d);
        rx = (rx + 1) % RX_COUNT;
        write_csr(0, ACK);
        if (ok)
            return n - 4;
    }
    return 0;
}

static bool match(const kernel_device_t *dev)
{
    const pci_device_t *p = dev->bus_data;
    return p->vendor_id == 0x1022 && p->device_id == 0x2000 && p->class_code == 2;
}

static void detach(kernel_device_t *dev)
{
    if (rings)
        ethernet_attach(NULL);
    rings = NULL;
    write_csr(0, STOP);
    status();
    retire_rings(dev->bus_data, &memory);
}

static bool probe(kernel_device_t *dev)
{
    static const ethernet_backend_t backend = {ready, address, send, receive};
    const pci_device_t *pci = dev->bus_data;
    if (ethernet_available() || wifi_present() || memory.virt)
        return false;
    io = pci_io_bar(pci, 0, 32);
    if (!io || (io & 31))
        goto restore;
    /* The boot ROM may have left the card in dword mode. */
    (void)inl(io + 0x18);
    (void)inw(io + RESET);
    timer_sleep(1);
    if (status() != STOP)
        goto restore;
    outw(io + RAP, 20);
    outw(io + BDP, 2);
    if ((inw(io + BDP) & 0xff) != 2)
        goto restore;
    outw(io + RAP, 2);
    outw(io + BDP, inw(io + BDP) | 2); /* auto-select media */
    if (!dma_alloc(&memory, sizeof(rings_t)))
        goto restore;
    dma_zero(&memory);
    rings_t *r = memory.virt;
    for (unsigned i = 0; i < 6; i++)
        r->mac[i] = inb(io + i);
    if ((r->mac[0] & 1) || !memcmp(r->mac, "\0\0\0\0\0", 6) ||
        !pci_enable_bus_master(pci)) {
        dma_free(&memory);
        goto restore;
    }
    r->sizes = (TX_BITS << 12) | (RX_BITS << 4);
    r->rx_base = memory.phys + __builtin_offsetof(rings_t, rx);
    r->tx_base = memory.phys + __builtin_offsetof(rings_t, tx);
    for (unsigned i = 0; i < RX_COUNT; i++) {
        r->rx[i].address = memory.phys + (r->input[i] - (uint8_t *)r);
        post(&r->rx[i]);
    }
    for (unsigned i = 0; i < TX_COUNT; i++)
        r->tx[i].address = memory.phys + (r->output[i] - (uint8_t *)r);
    write_csr(1, memory.phys);
    write_csr(2, memory.phys >> 16);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    write_csr(0, INIT);
    for (unsigned i = 0; i < 100 && !(status() & (INIT_DONE | MEMORY_ERROR)); i++)
        timer_sleep(1);
    if ((status() & (INIT_DONE | MEMORY_ERROR)) != INIT_DONE)
        goto fail;
    write_csr(0, START | INIT_DONE);
    if ((status() & TX_RX_ON) != TX_RX_ON)
        goto fail;
    rings = r;
    rx = tx = 0;
    ethernet_attach(&backend);
    klog("[net ] PCnet %02x:%02x:%02x:%02x:%02x:%02x\n",
         r->mac[0], r->mac[1], r->mac[2], r->mac[3], r->mac[4], r->mac[5]);
    return true;
fail:
    klog("[net ] PCnet initialization failed, CSR0=%04x\n", status());
    detach(dev);
    return false;
restore:
    pci_config_write16(pci->bus, pci->slot, pci->func, 4, pci->command);
    return false;
}

static kernel_driver_t pcnet_driver = {
    .name = "pcnet", .bus = DEVICE_BUS_PCI, .match = match, .probe = probe, .remove = detach
};
DEVICE_MODULE(pcnet_driver, INIT_FALLBACK);
