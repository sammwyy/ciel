/* Polling Realtek Ethernet. The 8139 byte ring and 816x descriptor engines
 * share the station address and PCI setup, not a DMA layout. */
#include "pci_dma.h"
#include "rtl_ring.h"
#include <arch/platform.h>
#include <ciel/mm/dma.h>
#include <ciel/device/driver.h>
#include <ciel/net/ethernet.h>
#include <ciel/net/wifi.h>

enum {
    TSD = 0x10, TX_BASE = 0x20, RX_BUFFER = 0x30, CMD = 0x37, POLL = 0x38,
    CAPR = 0x38, IMR = 0x3c, ISR = 0x3e, TX_CONFIG = 0x40, RX_CONFIG = 0x44,
    CONFIG = 0x50, PHY = 0x60, RX_LIMIT = 0xda, CPLUS = 0xe0, RX_BASE = 0xe4,
    TX_LIMIT = 0xec, RESET = 16, RX_TX = 12, LEGACY_BYTES = 8192,
    ACCEPT = 0x0a /* broadcast + physical match */
};

static volatile uint8_t *base;
static dma_buffer_t mem;
static uint8_t mac[6], *rx_buf, *tx_buf;
static unsigned rx, tx;
static rtl_desc_t *rx_desc, *tx_desc;

#define R8(off)  (*(volatile uint8_t *)(base + (off)))
#define R16(off) (*(volatile uint16_t *)(base + (off)))
#define R32(off) (*(volatile uint32_t *)(base + (off)))

static bool ready(void) { return base != NULL; }
static const uint8_t *address(void) { return mac; }

static bool send(const void *data, size_t length)
{
    if (!ready() || !data || !length || length > 1518)
        return false;
    if (tx_desc) {
        if (!rtl_transmit(tx_desc, &tx, tx_buf, data, length))
            return false;
        R8(POLL) = 0x40;
    } else {
        unsigned reg = TSD + 4 * tx;
        if (!(R32(reg) & (1 << 13)))
            return false;
        uint8_t *p = tx_buf + tx * RTL_BUFFER;
        memcpy(p, data, length);
        if (length < 60)
            memset(p + length, 0, 60 - length);
        __atomic_thread_fence(__ATOMIC_RELEASE);
        R32(reg) = (8u << 16) | MAX(length, 60u);
        tx = (tx + 1) % RTL_TX;
    }
    R16(ISR) = 0x0c;
    return true;
}

static size_t receive(void *data, size_t capacity)
{
    if (!ready() || !data)
        return 0;
    if (rx_desc) {
        size_t n = rtl_receive(rx_desc, &rx, rx_buf, data, capacity);
        R16(ISR) = 0x53;
        return n;
    }
    if (R8(CMD) & 1)
        return 0;
    /* RCR.WRAP leaves a contiguous packet in the spill area past 8 KiB. */
    uint32_t header = __atomic_load_n((uint32_t *)(rx_buf + rx), __ATOMIC_ACQUIRE);
    unsigned len = header >> 16;
    if (len == 0xfff0) /* FIFO transfer still in progress */
        return 0;
    if (len < 18 || len > 1522) {
        R8(CMD) = 4;
        rx = 0;
        R32(RX_BUFFER) = mem.phys;
        R8(CMD) = RX_TX;
        R32(RX_CONFIG) = 0xe780 | ACCEPT;
        R16(ISR) = 0x53;
        return 0;
    }
    bool ok = (header & 0x3f) == 1 && len - 4 <= capacity;
    if (ok)
        memcpy(data, rx_buf + rx + 4, len - 4);
    rx = ALIGN_UP(rx + 4 + len, 4u) % LEGACY_BYTES;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    R16(CAPR) = (uint16_t)(rx - 16);
    R16(ISR) = 0x53;
    return ok ? len - 4 : 0;
}

static void legacy(void)
{
    rx_buf = mem.virt;
    tx_buf = rx_buf + LEGACY_BYTES + RTL_BUFFER;
    R32(RX_BUFFER) = mem.phys;
    for (unsigned i = 0; i < RTL_TX; i++)
        R32(TX_BASE + 4 * i) = mem.phys + LEGACY_BYTES + (i + 1) * RTL_BUFFER;
    R8(CMD) = RX_TX;
    R32(TX_CONFIG) = 0x03000700;
    R32(RX_CONFIG) = 0xe780 | ACCEPT;
}

static void gigabit(void)
{
    tx_desc = mem.virt;
    rx_desc = (void *)((uint8_t *)mem.virt + 256);
    tx_buf = (uint8_t *)mem.virt + PAGE_SIZE;
    rx_buf = tx_buf + RTL_TX * RTL_BUFFER;
    for (unsigned i = 0; i < RTL_TX; i++)
        tx_desc[i].low = mem.phys + PAGE_SIZE + i * RTL_BUFFER;
    for (unsigned i = 0; i < RTL_RX; i++) {
        rx_desc[i].low = mem.phys + PAGE_SIZE + (RTL_TX + i) * RTL_BUFFER;
        rtl_release(&rx_desc[i], RTL_BUFFER | (i == RTL_RX - 1 ? END : 0));
    }
    R8(CONFIG) = 0xc0;
    R16(CPLUS) = (R16(CPLUS) & ~0x60u) | 8; /* no VLAN stripping or checksum offload */
    R16(RX_LIMIT) = 1522;
    R8(TX_LIMIT) = 0x3f;
    R32(TX_BASE + 4) = R32(RX_BASE + 4) = 0;
    R32(TX_BASE) = mem.phys;
    R32(RX_BASE) = mem.phys + 256;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    R8(CMD) = RX_TX;
    R32(TX_CONFIG) = 0x03000700;
    R32(RX_CONFIG) = 0xe700 | ACCEPT;
    R8(CONFIG) = 0;
    /* Legacy PHYAR interface, auto-negotiation enabled. Do not upload
     * vendor-specific firmware or program revision-specific PHY pages. */
    if (!(R8(0x6c) & 2)) {
        R32(PHY) = 0x80001200;
        for (unsigned i = 0; i < 150 && !(R8(0x6c) & 2); i++)
            timer_sleep(10);
    }
}

static bool match(const kernel_device_t *dev)
{
    const pci_device_t *p = dev->bus_data;
    return p->vendor_id == 0x10ec && p->class_code == 2 &&
           (p->device_id == 0x8139 || p->device_id == 0x8168 || p->device_id == 0x8169);
}

static bool reset_engine(void)
{
    R16(IMR) = 0;
    R8(CMD) = RESET;
    for (unsigned i = 0; i < 100 && (R8(CMD) & RESET); i++)
        timer_sleep(1);
    return !(R8(CMD) & RESET);
}

static void detach(kernel_device_t *dev)
{
    ethernet_attach(NULL);
    reset_engine();
    base = NULL;
    tx_desc = rx_desc = NULL;
    rx_buf = tx_buf = NULL;
    retire_rings(dev->bus_data, &mem);
}

static bool probe(kernel_device_t *dev)
{
    static const ethernet_backend_t backend = {ready, address, send, receive};
    const pci_device_t *p = dev->bus_data;
    if (ethernet_available() || wifi_present() || mem.virt)
        return false;
    bool classic = p->device_id == 0x8139;
    base = pci_mmio(p, p->device_id == 0x8168 ? 2 : 1, 256);
    if (!base || ((uintptr_t)base & 255))
        goto fail;
    if (classic)
        R8(0x52) = 0;
    if (!reset_engine())
        goto fail;
    R16(ISR) = 0xffff;
    for (unsigned i = 0; i < 6; i++)
        mac[i] = R8(i);
    if ((mac[0] & 1) || !memcmp(mac, "\0\0\0\0\0", 6))
        goto fail;
    unsigned bytes = classic ? LEGACY_BYTES + (1 + RTL_TX) * RTL_BUFFER :
                               PAGE_SIZE + (RTL_RX + RTL_TX) * RTL_BUFFER;
    if (!dma_alloc(&mem, bytes))
        goto fail;
    if (!pci_enable_bus_master(p)) {
        dma_free(&mem);
        goto fail;
    }
    dma_zero(&mem);
    rx = tx = 0;
    if (classic)
        legacy();
    else
        gigabit();
    ethernet_attach(&backend);
    klog("[rtl ] RTL%04x: %02x:%02x:%02x:%02x:%02x:%02x\n", p->device_id,
         mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return true;
fail:
    base = NULL;
    pci_config_write16(p->bus, p->slot, p->func, 4, p->command);
    return false;
}

static kernel_driver_t realtek_driver = {
    .name = "realtek", .bus = DEVICE_BUS_PCI, .match = match, .probe = probe, .remove = detach
};
DEVICE_MODULE(realtek_driver, INIT_FALLBACK);
