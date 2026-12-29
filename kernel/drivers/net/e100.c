/* Intel 8255x Software Developer Manual, rev 1.3, chapter 6.
 * Simplified command blocks and RFDs; the BSP polls both units. */
#include "pci_dma.h"
#include <arch/io.h>
#include <arch/platform.h>
#include <ciel/device/driver.h>
#include <ciel/lib/string.h>
#include <ciel/mm/dma.h>
#include <ciel/net/ethernet.h>
#include <ciel/net/wifi.h>

enum {
    SCB = 0, ACK = 1, COMMAND = 2, MASK = 3, POINTER = 4, PORT = 8, EEPROM = 14, MDI = 16,
    CU_START = 0x10, CU_BASE = 0x60, RU_START = 1, RU_BASE = 6,
    IA = 1, CONFIG = 2, TRANSMIT = 4, END = 0x8000, COMPLETE = 0x8000, OK = 0x2000,
    RX = 8, TX = 4, BUFFER = 1536, CS = 2, CLOCK = 1, DI = 4, DO = 8
};

typedef struct {
    uint16_t status, command;
    uint32_t link, buffer;
    uint16_t count, size;
    uint8_t data[BUFFER];
} frame_t;

typedef struct {
    frame_t rx[RX], tx[TX];
} rings_t;

static uint16_t io;
static uint8_t mac[6];
static unsigned phy, rx, tx;
static dma_buffer_t memory;
static rings_t *rings;
static uint64_t next_check;
static bool link;

static bool clock_bit(bool bit)
{
    unsigned v = CS | (bit ? DI : 0);
    outw(io + EEPROM, v);
    io_wait();
    outw(io + EEPROM, v | CLOCK);
    io_wait();
    return inw(io + EEPROM) & DO;
}

static bool station_address(void)
{
    unsigned width = 0;
    for (unsigned word = 0; word < 3; word++) {
        outw(io + EEPROM, CS);
        clock_bit(1);
        clock_bit(1);
        clock_bit(0); /* READ */
        if (!word) {
            /* The dummy zero terminates the 93C46/66 address field. */
            do {
                width++;
            } while (clock_bit(0) && width < 9);
            if (width != 6 && width != 8) {
                outw(io + EEPROM, 0);
                return false;
            }
        } else {
            for (unsigned i = width; i; i--)
                clock_bit((word >> (i - 1)) & 1);
        }
        unsigned value = 0;
        for (unsigned i = 0; i < 16; i++)
            value = value * 2 + clock_bit(0);
        outw(io + EEPROM, 0);
        mac[word * 2] = value;
        mac[word * 2 + 1] = value >> 8;
    }
    return !(mac[0] & 1) && memcmp(mac, "\0\0\0\0\0", 6);
}

static unsigned phy_status(void)
{
    outl(io + MDI, (2 << 26) | (phy << 21) | (1 << 16));
    for (unsigned i = 0; i < 4096; i++) {
        uint32_t v = inl(io + MDI);
        if (v & (1 << 28))
            return v & 0xffff;
    }
    return 0xffff;
}

static void check_link(void)
{
    uint64_t now = timer_ticks();
    if (now < next_check)
        return;
    next_check = now + 500;
    phy_status(); /* BMSR link-down is latched. */
    unsigned status = phy_status();
    bool up = status != 0xffff && (status & 4);
    if (up != link)
        klog("[e100] PHY %u link %s\n", phy, up ? "up" : "down");
    link = up;
}

static bool command(unsigned code, uintptr_t pointer)
{
    for (unsigned i = 0; i < 10000; i++) {
        if (inb(io + COMMAND))
            continue;
        outb(io + ACK, 0xfc);
        __atomic_thread_fence(__ATOMIC_RELEASE);
        outl(io + POINTER, pointer);
        outb(io + COMMAND, code);
        return true;
    }
    return false;
}

static uintptr_t physical(frame_t *frame)
{
    return memory.phys + ((uint8_t *)frame - (uint8_t *)memory.virt);
}

static bool action(frame_t *cb, unsigned opcode)
{
    cb->command = END | opcode;
    cb->status = 0;
    if (!command(CU_START, physical(cb)))
        return false;
    for (unsigned i = 0; i < 100000; i++) {
        unsigned status = __atomic_load_n(&cb->status, __ATOMIC_ACQUIRE);
        if (status & COMPLETE)
            return status & OK;
        io_wait();
    }
    return false;
}

static bool ready(void) { return rings != NULL; }
static const uint8_t *address(void) { return mac; }

static bool send(const void *data, size_t length)
{
    if (!data || !length || length > 1518)
        return false;
    check_link();
    if (!link)
        return false;
    frame_t *cb = &rings->tx[tx];
    if (!(__atomic_load_n(&cb->status, __ATOMIC_ACQUIRE) & COMPLETE))
        return false;
    cb->buffer = UINT32_MAX;
    cb->count = length | 0x8000;
    cb->size = 0x20; /* transmit threshold, no external TBDs */
    memcpy(cb->data, data, length);
    tx = (tx + 1) % TX;
    return action(cb, TRANSMIT);
}

static size_t receive(void *data, size_t capacity)
{
    check_link();
    for (unsigned i = 0; i < RX; i++) {
        frame_t *r = &rings->rx[rx];
        unsigned status = __atomic_load_n(&r->status, __ATOMIC_ACQUIRE);
        if (!(status & COMPLETE)) {
            /* Restart only after draining all frames up to the old EL. */
            unsigned state = inb(io + SCB) & 0x3c;
            if (state == 8 || !state)
                command(RU_START, physical(r));
            break;
        }
        unsigned n = r->count & 0x3fff;
        /* Simplified mode never chains payloads. Some controllers report
         * just the byte count, without RBD EOF, on a completed RFD. */
        bool valid = (status & OK) && n >= 14 && n <= 1518 && n <= capacity && data;
        if (valid)
            memcpy(data, r->data, n);
        r->count = r->status = 0;
        r->command = END;
        __atomic_store_n(&rings->rx[(rx + RX - 1) % RX].command, 0, __ATOMIC_RELEASE);
        rx = (rx + 1) % RX;
        if (valid)
            return n;
    }
    return 0;
}

static bool match(const kernel_device_t *d)
{
    const pci_device_t *p = d->bus_data;
    return p->vendor_id == 0x8086 && p->class_code == 2 && !p->subclass &&
           (p->device_id == 0x1229 || p->device_id == 0x1209);
}

static void detach(kernel_device_t *d)
{
    if (rings)
        ethernet_attach(NULL);
    rings = NULL;
    outl(io + PORT, 0);
    timer_sleep(10);
    retire_rings(d->bus_data, &memory);
}

static bool probe(kernel_device_t *d)
{
    static const ethernet_backend_t backend = {ready, address, send, receive};
    /* Standard TCB, simplified RX, MII, broadcast, pad short frames, no CRC. */
    static const uint8_t config[] = {
        22, 8, 0, 0, 0, 0x80, 0x32, 2, 1, 0, 0x2e, 0,
        0x60, 0, 0xf2, 0x48, 0, 0x40, 0xf2, 0x80, 0x3f, 5
    };
    const pci_device_t *p = d->bus_data;
    if (ethernet_available() || wifi_present() || memory.virt)
        return false;
    io = pci_io_bar(p, 1, 64);
    if (!io || (io & 63))
        goto restore;
    outl(io + PORT, 0);
    timer_sleep(10);
    outb(io + MASK, 1);
    if (!station_address()) {
        klog("[e100] invalid station EEPROM\n");
        goto restore;
    }
    for (phy = 1; phy < 32; phy++) {
        unsigned status = phy_status();
        if (status && status != 0xffff)
            break;
    }
    if (phy == 32 || !dma_alloc(&memory, sizeof(rings_t)))
        goto restore;
    dma_zero(&memory);
    rings_t *r = memory.virt;
    for (unsigned i = 0; i < RX; i++) {
        r->rx[i].link = physical(&r->rx[(i + 1) % RX]);
        r->rx[i].buffer = UINT32_MAX;
        r->rx[i].size = BUFFER;
    }
    r->rx[RX - 1].command = END;
    for (unsigned i = 0; i < TX; i++) {
        r->tx[i].link = physical(&r->tx[(i + 1) % TX]);
        r->tx[i].status = COMPLETE;
    }
    if (!pci_enable_bus_master(p) || !command(CU_BASE, 0) || !command(RU_BASE, 0))
        goto fail;
    memcpy((uint8_t *)r->tx + 8, config, sizeof(config));
    if (!action(r->tx, CONFIG))
        goto fail;
    memcpy((uint8_t *)r->tx + 8, mac, sizeof(mac));
    if (!action(r->tx, IA) || !command(RU_START, memory.phys))
        goto fail;
    rings = r;
    rx = tx = next_check = 0;
    check_link();
    ethernet_attach(&backend);
    klog("[e100] %02x:%02x:%02x:%02x:%02x:%02x at %04x\n",
         mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], io);
    return true;
fail:
    detach(d);
    return false;
restore:
    pci_config_write16(p->bus, p->slot, p->func, 4, p->command);
    return false;
}

static kernel_driver_t driver = {
    .name = "e100", .bus = DEVICE_BUS_PCI, .match = match, .probe = probe, .remove = detach
};
DEVICE_MODULE(driver, INIT_FALLBACK);
