/* 3Com 89-0766-000 and 89-0931-000: 3C900-TPO and 3C905/B/C-TX.
 * A single terminating download descriptor avoids racing a cached DnNextPtr. */
#include "pci_dma.h"
#include <arch/io.h>
#include <arch/platform.h>
#include <ciel/device/driver.h>
#include <ciel/lib/string.h>
#include <ciel/mm/dma.h>
#include <ciel/net/ethernet.h>
#include <ciel/net/wifi.h>

enum {
    CMD = 14, BUSY = 0x1000, SELECT = 0x800, RX_RESET = 0x2800, TX_RESET = 0x5800,
    RX_ENABLE = 0x2000, TX_ENABLE = 0x4800, UP_UNSTALL = 0x3001,
    DOWNLOAD = 0x24, UPLOAD = 0x38, TX_STATUS = 0x1b,
    COMPLETE = 0x8000, ERROR = 0x4000, LAST_FRAGMENT = 0x80000000u,
    RX = 8, BUFFER = 1536, TPO = 0x9000, EXTERNAL_MII = 0x9050,
    CYCLONE = 0x9055, TORNADO = 0x9200
};

typedef struct {
    uint32_t next, status, address, length;
} packet_t;

typedef struct {
    packet_t up[RX], down;
    uint8_t input[RX][BUFFER], output[BUFFER];
} lists_t;

static uint16_t io;
static uint8_t mac[6];
static dma_buffer_t memory;
static lists_t *lists;
static unsigned rx, model, phy;
static uint64_t next_link;
static bool linked, internal;

static bool idle(unsigned offset, unsigned mask)
{
    for (unsigned i = 0; i < 10000; i++)
        if (!(inw(io + offset) & mask))
            return true;
    return false;
}

static bool command(unsigned value)
{
    if (!idle(CMD, BUSY))
        return false;
    outw(io + CMD, value);
    return idle(CMD, BUSY);
}

static bool eeprom_read(unsigned index, unsigned *word)
{
    if (!idle(10, 0x8000))
        return false;
    outw(io + 10, 0x80 | index);
    if (!idle(10, 0x8000))
        return false;
    *word = inw(io + 12);
    return true;
}

static bool station(void)
{
    if (!command(SELECT))
        return false;
    unsigned word;
    /* Table 11: require compatibility level zero, full bus mastering
     * and Type 0 DPDs without a length in FrameStartHeader. */
    if (model == TORNADO &&
        (!eeprom_read(3, &word) || word != TORNADO ||
         !eeprom_read(14, &word) || (word >> 8) ||
         !eeprom_read(16, &word) || word == 0xffff || (word & 0x220) != 0x220))
        return false;
    for (unsigned i = 0; i < 3; i++) {
        if (!eeprom_read(10 + i, &word))
            return false;
        mac[2 * i] = word >> 8;
        mac[2 * i + 1] = word;
    }
    if ((mac[0] & 1) || !memcmp(mac, "\0\0\0\0\0", 6) || !command(SELECT | 2))
        return false;
    for (unsigned i = 0; i < 6; i += 2) {
        outw(io + i, mac[i] | mac[i + 1] << 8);
        outw(io + 6 + i, 0);
    }
    return true;
}

static unsigned clock_mii(unsigned bits)
{
    outw(io + 8, bits);
    io_wait();
    outw(io + 8, bits | 1);
    io_wait();
    return (inw(io + 8) >> 1) & 1;
}

static unsigned mii(unsigned reg)
{
    unsigned header = (6 << 10) | (phy << 5) | reg;
    for (unsigned i = 0; i < 32; i++)
        clock_mii(6);
    for (int i = 13; i >= 0; i--)
        clock_mii(4 | (((header >> i) & 1) << 1));
    clock_mii(0);
    unsigned missing = clock_mii(0), value = 0;
    for (unsigned i = 0; i < 16; i++)
        value = (value << 1) | clock_mii(0);
    clock_mii(0);
    return missing ? 0xffff : value;
}

static bool media(void)
{
    if (!command(SELECT | 4))
        return false;
    if (model == TPO) {
        outw(io + 10, 0xc0); /* jabber guard and link beat */
        return true;
    }
    if (internal) {
        phy = 24;
        unsigned status = mii(1);
        return status && status != 0xffff;
    }
    /* The DP83840 is external. Address 18h is reserved for the
     * on-chip transceiver, not an alias for an external PHY. */
    for (phy = 0; phy < 32; phy++) {
        if (phy == 24)
            continue;
        unsigned status = mii(1);
        if (status && status != 0xffff)
            return true;
    }
    return false;
}

static void link_update(void)
{
    uint64_t now = timer_ticks();
    if (now < next_link)
        return;
    next_link = now + 1000;
    linked = false;
    if (!command(SELECT | 4))
        return;
    if (model == TPO) {
        unsigned media_status = inw(io + 10);
        linked = media_status != 0xffff && (media_status & 0x800);
        return;
    }
    mii(1);
    unsigned status = mii(1);
    if (status == 0xffff || !(status & 4))
        return;
    unsigned local = mii(4), partner = mii(5);
    if (local == 0xffff || partner == 0xffff)
        return;
    unsigned modes = local & partner;
    bool full = (status & 32) && ((modes & 0x100) || (!(modes & 0x80) && (modes & 0x40)));
    if (command(SELECT | 3)) {
        outw(io + 6, (inw(io + 6) & ~32u) | (full ? 32 : 0));
        linked = true;
    }
}

static bool ready(void) { return lists != NULL; }
static const uint8_t *address(void) { return mac; }

static bool reset_tx(void)
{
    if (!command(TX_RESET))
        return false;
    if (internal)
        outb(io + 0x2d, 0); /* DnPoll must not retain a terminating DPD. */
    else
        outb(io + 0x2f, 6); /* TxFreeThresh: one 1536-byte packet */
    return true;
}

static bool send(const void *data, size_t n)
{
    link_update();
    if (!linked || !data || !n || n > 1518)
        return false;
    unsigned status = inb(io + TX_STATUS);
    if (status & 0x80) {
        outb(io + TX_STATUS, 0);
        if ((status & 0x3c) && (!reset_tx() || !command(TX_ENABLE)))
            return false;
    }
    if (inl(io + DOWNLOAD))
        return false;
    memcpy(lists->output, data, n);
    unsigned length = MAX(60u, n);
    if (!internal)
        length = ALIGN_UP(length, 2u);
    memset(lists->output + n, 0, length - n);
    lists->down.status = internal ? 0 : length;
    lists->down.length = LAST_FRAGMENT | length;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    outl(io + DOWNLOAD, memory.phys + RX * sizeof(packet_t));
    return true;
}

static size_t receive(void *data, size_t capacity)
{
    link_update();
    for (unsigned i = 0; i < RX; i++) {
        packet_t *up = &lists->up[rx];
        unsigned status = __atomic_load_n(&up->status, __ATOMIC_ACQUIRE);
        if (!(status & COMPLETE))
            break;
        unsigned n = status & 0x1fff;
        bool valid = !(status & ERROR) && data && n >= 14 && n <= 1518 && n <= capacity;
        if (valid)
            memcpy(data, lists->input[rx], n);
        __atomic_store_n(&up->status, 0, __ATOMIC_RELEASE);
        rx = (rx + 1) % RX;
        if (!command(UP_UNSTALL))
            break;
        if (valid)
            return n;
    }
    return 0;
}

static bool match(const kernel_device_t *d)
{
    const pci_device_t *p = d->bus_data;
    if (p->vendor_id != 0x10b7 || p->class_code != 2 || p->subclass)
        return false;
    /* Original 40-0336 ASICs do not implement the B revision encoding. */
    if (p->device_id == TPO || p->device_id == EXTERNAL_MII)
        return p->revision != 0xff;
    if (p->device_id == TORNADO)
        return p->revision == 0x78;
    unsigned chip = p->revision >> 5;
    /* RevisionId, pp. 71-72: other vendor codes are reserved. */
    return p->device_id == CYCLONE &&
           (!chip || ((chip == 1 || chip == 3) && !(p->revision & 3)));
}

static void detach(kernel_device_t *d)
{
    if (lists)
        ethernet_attach(NULL);
    lists = NULL;
    if (command(0x3000)) /* UpStall */
        outl(io + UPLOAD, 0);
    if (command(0x3002)) /* DnStall */
        outl(io + DOWNLOAD, 0);
    command(RX_RESET);
    command(TX_RESET);
    retire_rings(d->bus_data, &memory);
}

static bool probe(kernel_device_t *d)
{
    static const ethernet_backend_t backend = {ready, address, send, receive};
    const pci_device_t *p = d->bus_data;
    if (ethernet_available() || wifi_present() || memory.virt)
        return false;
    model = p->device_id;
    internal = model == CYCLONE || model == TORNADO;
    io = pci_io_bar(p, 0, internal ? 128 : 64);
    if (!io || (io & (internal ? 127 : 63)))
        goto restore;
    unsigned option = model == TPO ? 8 : model == EXTERNAL_MII ? 64 : 2;
    unsigned xcvr = model == TPO ? 0 : model == EXTERNAL_MII ? 6 : 8;
    if (!command(0x7000) || !command(0x7800) || !command(SELECT | 3) ||
        !(inw(io + 8) & option))
        goto restore;
    unsigned mask = internal ? 15 : 7;
    outl(io, (inl(io) & ~(mask << 20)) | (xcvr << 20));
    if (!command(RX_RESET) || !reset_tx() || !command(0x8fff) ||
        !station() || !media() || !dma_alloc(&memory, sizeof(lists_t)))
        goto restore;
    dma_zero(&memory);
    lists_t *l = memory.virt;
    for (unsigned i = 0; i < RX; i++) {
        l->up[i].next = memory.phys + ((i + 1) % RX) * sizeof(packet_t);
        l->up[i].address = memory.phys + (l->input[i] - (uint8_t *)l);
        l->up[i].length = LAST_FRAGMENT | BUFFER;
    }
    l->down.address = memory.phys + (l->output - (uint8_t *)l);
    if (!command(0x8005) || !command(0x3000) || !pci_enable_bus_master(p))
        goto fail;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    outl(io + UPLOAD, memory.phys);
    if (!command(UP_UNSTALL) || !command(TX_ENABLE) || !command(RX_ENABLE))
        goto fail;
    lists = l;
    rx = next_link = 0;
    link_update();
    ethernet_attach(&backend);
    return true;
fail:
    detach(d);
    return false;
restore:
    pci_config_write16(p->bus, p->slot, p->func, 4, p->command);
    return false;
}

static kernel_driver_t driver = {
    .name = "3c59x", .bus = DEVICE_BUS_PCI, .match = match, .probe = probe, .remove = detach
};
DEVICE_MODULE(driver, INIT_FALLBACK);
