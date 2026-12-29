/* RTL8821CE PCIe transport. Register sequences adapted from Realtek rtw88
 * (BSD-3-Clause, Copyright 2018-2019 Realtek Corporation, see third_party/rtl8821ce). */
#include <arch/io.h>
#include <ciel/core/module.h>
#include <ciel/device/driver.h>
#include <ciel/fs/vfs.h>
#include <ciel/lib/string.h>
#include <ciel/mm/dma.h>
#include <ciel/mm/heap.h>
#include "rtl.h"

enum { RX = 16, TX = 8, TX_SIZE = 2048, DESC = 48, FW_BYTES = 139472 };
enum { CTRL = 0x300, CR = 0x100, MCU = 0x80, DDMA = 0x1208,
       BCN = 0x204, RX_IDX = 0x3b4, TX_IDX = 0x3a8, MGMT_IDX = 0x3b0 };
typedef struct { uint16_t length, flags; uint32_t addr; } buffer_t;
typedef struct { buffer_t header, payload; } tx_t;
typedef struct {
    tx_t beacon, tx[2][TX];
    buffer_t rx[RX];
} descriptors_t;

volatile uint8_t *mmio;
static dma_buffer_t desc, rx[RX], tx[2], staging;
static descriptors_t *rings;
static unsigned head, tail[2], rx_tag;
static uint16_t saved_command;
static bool active;

bool rtl_wait(unsigned reg, uint32_t mask, uint32_t value)
{
    for (unsigned i = 0; i < 50000; i++) {
        uint32_t v = r32(reg);
        if (v == UINT32_MAX)
            break;
        if ((v & mask) == value)
            return true;
        io_wait();
    }
    klog("[wifi] timeout at %04x: %08x\n", reg, r32(reg));
    return false;
}

static bool power_on(void)
{
    if (r32(0xf0) == UINT32_MAX)
        return false;
    w8(0x1c, 0);
    w8(0x75, r8(0x75) | 1);
    update(0x64, 0x30000000, 0x30000000);
    update(0x4c, 0x06000000, 0);
    w8(0x40, r8(0x40) | 4);
    w8(2, r8(2) & ~3);
    w8(0x1f, r8(0x1f) & ~7);
    w8(0xef, r8(0xef) & ~7);
    if (r8(CR) == 0xea) {
        w8(5, r8(5) & ~0x9c);
        w16(CTRL, 0);
        if (!rtl_wait(4, 1u << 17, 1u << 17))
            return false;
        w8(0x75, r8(0x75) & ~1);
        w8(6, r8(6) | 1);
        w8(5, (r8(5) & ~0x98) | 1);
        if (!rtl_wait(4, 0x100, 0))
            return false;
        w8(0x20, r8(0x20) | 8);
        w8(0x74, r8(0x74) | 0x20);
        w8(0x22, r8(0x22) & ~2);
        w8(0x62, r8(0x62) | 0xe0);
        w8(0x61, r8(0x61) & ~0xe0);
        w8(0x7c, r8(0x7c) & ~2);
    }
    w32(0xb0, 0);
    w32(0xb8, 0);
    w32(0x10b0, 0);
    w32(0x10b8, 0);
    w8(CR, 0);
    update(0x1080, 0x10100, 0x10100);
    w8(3, (r8(3) | 0xd8) & ~4);
    w8(0x1d, r8(0x1d) & ~1);
    w8(0x1103, (r8(0x1103) & 0xf0) | 12);
    update(MCU, 1 << 20, 0);
    update(0x40, 1 << 19, 0);
    return true;
}

bool rtl_efuse(const uint8_t *raw, unsigned bytes, uint8_t map[512])
{
    memset(map, 255, 512);
    for (unsigned p = 0; p < bytes;) {
        unsigned h = raw[p++], block = h >> 4;
        if (h == 255)
            break;
        if ((h & 31) == 15) {
            if (p == bytes)
                return false;
            block = (h >> 5) | ((raw[p] & 0xf0) >> 1);
            h = raw[p++];
            if (h == 255)
                break;
        }
        for (unsigned i = 0; i < 4; i++) {
            if (h & (1u << i))
                continue;
            if (block >= 64 || bytes - p < 2)
                return false;
            memcpy(map + block * 8 + i * 2, raw + p, 2);
            p += 2;
        }
    }
    return map[0] == 0x29 && map[1] == 0x81 &&
           !(map[0xd0] & 1) && memcmp(map + 0xd0, "\0\0\0\0\0", 6);
}

static bool read_board(uint8_t *map)
{
    uint8_t raw[512 - 96]; /* Last 96 bytes are protected. Never enable programming. */
    update(0x34, 0x80000300, 0);
    uint32_t control = r32(0x30) & ~0x8003ffffu;
    for (unsigned i = 0; i < sizeof(raw); i++) {
        w32(0x30, control | (i << 8));
        if (!rtl_wait(0x30, 1u << 31, 1u << 31))
            return false;
        raw[i] = r8(0x30);
    }
    return rtl_efuse(raw, sizeof(raw), map);
}

static void setup_dma(void)
{
    w8(CTRL + 3, r8(CTRL + 3) | 0xf7);
    memset(rings, 0, sizeof(*rings));
    for (unsigned i = 0; i < RX; i++)
        rings->rx[i] = (buffer_t){4096, 0xffff, rx[i].phys};
    w32(0x308, desc.phys);
    w16(0x388, TX);
    w32(0x328, desc.phys + __builtin_offsetof(descriptors_t, tx[0]));
    w16(0x380, TX);
    w32(0x310, desc.phys + __builtin_offsetof(descriptors_t, tx[1]));
    w16(0x382, RX);
    w32(0x338, desc.phys + __builtin_offsetof(descriptors_t, rx));
    w32(0x39c, UINT32_MAX);
    w32(0x1330, 0x10100);
    w32(CTRL, r32(CTRL) | 0x108000);
    head = tail[0] = tail[1] = rx_tag = 0;
}

static void packet(tx_t *bd, dma_buffer_t *mem, unsigned offset,
                   const uint8_t *data, unsigned n, unsigned queue)
{
    uint32_t *d = (uint32_t *)((uint8_t *)mem->virt + offset);
    uint32_t addr = mem->phys + offset;
    memset(d, 0, DESC);
    d[0] = n | (DESC << 16) | (1 << 26) | ((uint32_t)(data[4] & 1) << 24);
    d[1] = (queue << 8) | ((station.status->channel > 14 ? 7u : 8u) << 16);
    d[3] = 0x500; /* Fixed legacy rate, no aggregation. */
    if (queue == 16) {
        d[0] |= 1u << 31;
        d[8] = 1 << 15;
    } else {
        d[4] = station.status->channel > 14 ? 4 : 0;
        d[9] = ((data[22] | data[23] << 8) >> 4) << 12;
    }
    memcpy((uint8_t *)d + DESC, data, n);
    bd->payload = (buffer_t){n, 0, addr + DESC};
    bd->header = (buffer_t){DESC, ((n + DESC + 127) >> 7) | (queue == 16 ? 0x8000 : 0), addr};
    __asm__ volatile("" ::: "memory");
}

bool rtl_tx(const uint8_t *data, unsigned n)
{
    if (n < 24 || n > TX_SIZE - DESC)
        return false;
    unsigned q = (data[0] & 12) == 0, reg = q ? MGMT_IDX : TX_IDX;
    unsigned i = tail[q], next = (i + 1) % TX;
    if (next == (r16(reg + 2) & 0xfff))
        return false;
    packet(&rings->tx[q][i], &tx[q], i * TX_SIZE, data, n, q ? 18 : 0);
    tail[q] = next;
    w16(reg, next);
    return true;
}

unsigned rtl_rx(uint8_t *frame, unsigned capacity)
{
    for (unsigned count = 0; count < RX; count++) {
        unsigned wp = r16(RX_IDX + 2) & 0xfff;
        if (head == wp || wp >= RX)
            break;
        uint16_t tag = ((volatile buffer_t *)rings->rx)[head].flags;
        if (tag != rx_tag)
            break;
        __asm__ volatile("" ::: "memory");
        const uint32_t *d = rx[head].virt;
        unsigned n = d[0] & 0x3fff;
        unsigned off = 24 + ((d[0] >> 16) & 15) * 8 + ((d[0] >> 24) & 3);
        bool ok = !(d[0] & 0xc000) && !(d[2] & (1 << 28)) &&
                  n >= 24 && n <= capacity && off + n <= 4096;
        if (ok)
            memcpy(frame, (const uint8_t *)d + off, n);
        rings->rx[head] = (buffer_t){4096, 0xffff, rx[head].phys};
        rx_tag = (rx_tag + 1) % 8192;
        __asm__ volatile("" ::: "memory");
        head = (head + 1) % RX;
        w16(RX_IDX, head);
        if (ok)
            return n;
    }
    return 0;
}

static bool segment(const uint8_t *p, unsigned length, uint32_t dest)
{
    w32(DDMA, 1u << 25);
    for (unsigned i = 0; i < length; i += 4096) {
        unsigned n = MIN(4096u, length - i);
        w16(BCN, 0x8000);
        uint8_t cr = r8(CR + 1), txq = r8(0x422);
        w8(CR + 1, cr | 1);
        w8(0x422, txq & ~0x40);
        packet(&rings->beacon, &staging, 0, p + i, n, 16);
        w8(0x383, r8(0x383) | 0x10);
        bool sent = rtl_wait(BCN, 0x8000, 0x8000);
        w16(BCN, 0x8000);
        w8(0x422, txq);
        w8(CR + 1, cr);
        if (!sent || !rtl_wait(DDMA, 1u << 31, 0))
            return false;
        w32(0x1200, 0x18780000 + DESC);
        w32(0x1204, dest + i);
        w32(DDMA, 0xa0000000 | (i ? 1u << 24 : 0) | n);
        if (!rtl_wait(DDMA, 1u << 31, 0))
            return false;
    }
    if (r32(DDMA) & (1 << 27))
        return false;
    w8(MCU, r8(MCU) | (dest < 0x200000 ? 0x18 : 0x60));
    return true;
}

bool rtl_firmware_valid(const uint8_t *fw, size_t size)
{
    static const uint8_t digest[32] = {
        0x2e,0xf4,0x09,0xbc,0x41,0x85,0x49,0xfc,0xf2,0x94,0x06,0x1d,0xd0,0xca,0xe1,0xfc,
        0x22,0xfd,0x9d,0xa7,0x9b,0x60,0x52,0x49,0x50,0xb2,0x5d,0xe1,0x87,0x32,0xf3,0xf0
    };
    return size == FW_BYTES && module_digest_matches(fw, size, digest);
}

static bool download(const uint8_t *fw)
{
    if (!rtl_wait(0x1700, 1 << 29, 1 << 29))
        return false;
    w32(0x1700, 0x800f0038);
    if (!rtl_wait(0x1700, 1 << 29, 1 << 29))
        return false;
    uint32_t coex = r32(0x1708);
    w8(0x10d, 0xc0);
    w8(CR, 5);
    w32(0x1330, 1u << 31);
    w16(0x230, 512);
    w32(0x22c, r32(0x22c) | (1u << 31));
    w8(0x550, (r8(0x550) & ~8) | 16);
    w8(0x1082, r8(0x1082) & ~1);
    w8(9, r8(9) & ~0x40);
    w8(0x1082, r8(0x1082) | 1);
    w8(9, r8(9) | 0x40);
    w16(MCU, (r16(MCU) & 0x3800) | 1);
    /* The pinned 24.11 image contains DMEM, IMEM and EMEM, including
     * an eight-byte hardware checksum at the end of each segment. */
    const uint32_t *h = (const uint32_t *)fw;
    unsigned offset = 64;
    static const uint8_t addresses[] = {8,15,14}, sizes[] = {9,12,13};
    for (unsigned i = 0; i < 3; i++) {
        unsigned n = h[sizes[i]] + 8;
        if (n > FW_BYTES - offset || !segment(fw + offset, n, h[addresses[i]] & 0x7fffffff))
            return false;
        offset += n;
    }
    if (offset != FW_BYTES || (r8(MCU) & 0x78) != 0x78)
        return false;
    w8(CR, 0);
    w32(0x210, 4);
    w16(MCU, (r16(MCU) | 0x4000) & ~1);
    w8(0x1d, r8(0x1d) | 1);
    w8(3, r8(3) | 4);
    w32(0x1704, coex);
    w32(0x1700, 0xc00f0038);
    return rtl_wait(MCU, 0xffff, 0xc078);
}

static bool match(const kernel_device_t *device)
{
    const pci_device_t *p = device->bus_data;
    return p && p->vendor_id == 0x10ec && p->device_id == 0xc821 &&
           p->class_code == 2 && p->subclass == 0x80;
}

static void stop(kernel_device_t *device)
{
    const pci_device_t *p = device->bus_data;
    if (mmio) {
        w8(CR, 0);
        w8(3, r8(3) & ~4);
        w8(0x1f, 0);
        w8(2, r8(2) & ~3);
        (void)r8(CR);
        pci_config_write16(p->bus, p->slot, p->func, 4, saved_command & ~4);
        (void)pci_config_read16(p->bus, p->slot, p->func, 4);
        mmio = NULL;
    }
    for (unsigned i = 0; i < RX; i++)
        dma_free(&rx[i]);
    dma_free(&tx[0]);
    dma_free(&tx[1]);
    dma_free(&desc);
    dma_free(&staging);
    active = false;
}

static bool probe(kernel_device_t *device)
{
    const pci_device_t *p = device->bus_data;
    fs_node_t *file;
    if (active || ethernet_available())
        return false;
    const char *path = "/system/firmware/rtw8821c_fw.bin";
    if (fs_resolve(fs_root(), path, &file) != FS_OK) {
        klog("[wifi] RTL8821CE firmware unavailable: %s\n", path);
        return false;
    }
    if (file->type != FS_FILE || file->size != FW_BYTES) {
        klog("[wifi] RTL8821CE expected a %u-byte firmware file: %s\n", FW_BYTES, path);
        return false;
    }
    uint8_t *fw = kmalloc(FW_BYTES), map[512];
    const char *stage = "firmware allocation";
    if (!fw)
        goto fail;
    stage = "firmware read";
    if (!fs_read_at(file, 0, fw, FW_BYTES))
        goto fail;
    stage = "firmware digest";
    if (!rtl_firmware_valid(fw, FW_BYTES))
        goto fail;
    stage = "DMA allocation";
    if (!dma_alloc(&desc, sizeof(*rings)) || !dma_alloc(&staging, 4096 + DESC) ||
        !dma_alloc(&tx[0], TX_SIZE * TX) || !dma_alloc(&tx[1], TX_SIZE * TX))
        goto fail;
    for (unsigned i = 0; i < RX; i++)
        if (!dma_alloc(&rx[i], 4096))
            goto fail;
    rings = desc.virt;
    stage = "power";
    saved_command = pci_config_read16(p->bus, p->slot, p->func, 4);
    mmio = pci_mmio(p, 2, 65536);
    if (!mmio || !power_on())
        goto fail;
    stage = "eFuse";
    if (!read_board(map))
        goto fail;
    /* Gen1 PCIe PHY parameter for the 8821C. */
    w16(0x3f4, 0x6380);
    w8(0x3fb, 0);
    w8(0x3f8, 9 | 0x20);
    if (!rtl_wait(0x3f8, 0x20, 0))
        goto fail;
    setup_dma();
    stage = "firmware upload";
    if (!pci_enable_bus_master(p) || !download(fw))
        goto fail;
    setup_dma();
    stage = "radio";
    if (!rtl_radio_init(map))
        goto fail;
    kfree(fw);
    station_init(map + 0xd0);
    active = true;
    klog("[wifi] RTL8821CE firmware 24.11 ready, RFE %u\n", map[0xca] & 31);
    return true;
fail:
    klog("[wifi] RTL8821CE failed at %s\n", stage);
    kfree(fw);
    stop(device);
    return false;
}

static kernel_driver_t driver = {
    .name = "rtl8821ce", .bus = DEVICE_BUS_PCI, .match = match, .probe = probe, .remove = stop
};
static bool start(void) { return driver_register(&driver) && active && wifi_attach(&station); }
static void rollback(void) { driver_unregister(&driver); }
const module_entry_t ciel_module = {MODULE_ABI, MODULE_BUILD, start, rollback};
