/* Poll one non-NCQ command per port. No caller-owned memory is exposed to DMA. */
#include "ahci.h"
#include <arch/platform.h>
#include <ciel/fs/block.h>
#include <ciel/mm/dma.h>
#include <ciel/device/driver.h>
#include <ciel/mm/heap.h>
#include <ciel/lib/printf.h>
#include <ciel/lib/string.h>

typedef struct {
    volatile uint32_t *regs;
    dma_buffer_t dma;
    block_device_t device;
    block_monitor_t monitor;
    bool packet;
} port_t;

static bool wait_clear(volatile uint32_t *reg, uint32_t mask)
{
    for (unsigned i = 0; i < 2000000; i++) {
        if (!(*reg & mask))
            return true;
        __asm__ volatile("pause");
    }
    return false;
}

static bool stop(volatile uint32_t *p)
{
    p[CMD] &= ~START;
    if (!wait_clear(p + CMD, RUNNING))
        return false;
    p[CMD] &= ~FIS_ENABLE;
    return wait_clear(p + CMD, FIS_RUNNING);
}

static bool command(port_t *disk, uint8_t opcode, uint64_t lba, unsigned bytes, bool write)
{
    volatile uint32_t *p = disk->regs;
    if (disk->device.removed || (p[SSTS] & 15) != 3 ||
        !wait_clear(p + TFD, BUSY_DRQ) || p[CI] || p[SACT])
        return false;
    uint32_t *header = disk->dma.virt;
    uint8_t *fis = (uint8_t *)header + TABLE_OFFSET;
    memset(fis, 0, 144);
    header[0] = 5 | (disk->packet << 5) | (write << 6) | (bytes ? 1u << 16 : 0);
    header[1] = 0;
    header[2] = disk->dma.phys + TABLE_OFFSET;
    fis[0] = 0x27; /* register host-to-device FIS */
    fis[1] = 0x80;
    fis[2] = opcode;
    if (disk->packet) {
        fis[2] = 0xa0;
        fis[3] = 1; /* PACKET with DMA */
        uint8_t *cdb = fis + 64;
        cdb[0] = opcode;
        if (opcode == 3)
            cdb[4] = bytes;
        if (opcode == 0x28) {
            for (unsigned i = 0; i < 4; i++)
                cdb[2 + i] = lba >> (24 - i * 8);
            cdb[8] = 1;
        }
    } else if (opcode == 0x25 || opcode == 0x35) {
        fis[7] = 0x40;
        for (unsigned i = 0; i < 3; i++) {
            fis[4 + i] = lba >> (8 * i);
            fis[8 + i] = lba >> (24 + 8 * i);
        }
        fis[12] = 1;
    }
    if (bytes) {
        uint32_t *prdt = (uint32_t *)(fis + 128);
        prdt[0] = disk->dma.phys + DATA_OFFSET;
        prdt[3] = bytes - 1;
    }
    p[IS] = UINT32_MAX;
    p[SERR] = UINT32_MAX;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    p[CI] = 1;
    for (unsigned i = 0; i < 4000000; i++) {
        if (p[IS] & TASK_ERROR) {
            /* CHECK CONDITION (e.g. initial unit attention) may leave CI set. */
            p[CMD] &= ~START;
            if (!wait_clear(p + CMD, RUNNING))
                break;
            p[CMD] |= START;
            return false;
        }
        if (!(p[CI] & 1)) {
            __atomic_thread_fence(__ATOMIC_ACQUIRE);
            return !(p[TFD] & 1) && header[1] == bytes;
        }
        __asm__ volatile("pause");
    }
    stop(p);
    block_remove(&disk->device);
    return false;
}

static bool transfer(block_device_t *dev, uint64_t lba, void *buf, uint32_t n, bool write)
{
    port_t *disk = dev->private_data;
    if (!buf || (write && dev->read_only) || !n || lba >= dev->sector_count ||
        n > dev->sector_count - lba)
        return false;
    uint8_t *data = (uint8_t *)disk->dma.virt + DATA_OFFSET;
    uint8_t *cursor = buf;
    while (n--) {
        if (write)
            memcpy(data, cursor, dev->sector_size);
        if (!command(disk, disk->packet ? 0x28 : write ? 0x35 : 0x25,
                     lba++, dev->sector_size, write)) {
            if (disk->packet || (disk->regs[SSTS] & 15) != 3)
                block_remove(dev);
            return false;
        }
        if (!write)
            memcpy(cursor, data, dev->sector_size);
        cursor += dev->sector_size;
    }
    return true;
}

static bool read_blocks(block_device_t *dev, uint64_t lba, void *buf, uint32_t n)
{
    return transfer(dev, lba, buf, n, false);
}

static bool write_blocks(block_device_t *dev, uint64_t lba, const void *buf, uint32_t n)
{
    return transfer(dev, lba, (void *)buf, n, true);
}

static bool flush(block_device_t *dev)
{
    return command(dev->private_data, 0xea, 0, 0, false);
}

static bool identify(port_t *disk)
{
    block_device_t *dev = &disk->device;
    uint16_t *id = (uint16_t *)((uint8_t *)disk->dma.virt + DATA_OFFSET);
    dev->private_data = disk;
    dev->read = read_blocks;
    if (disk->packet) {
        for (unsigned i = 0; i < 3; i++) {
            if (!command(disk, 0x25, 0, 8, false)) {
                command(disk, 3, 0, 18, false);
                continue;
            }
            uint32_t capacity[2];
            memcpy(capacity, id, 8);
            dev->sector_count = 1ULL + __builtin_bswap32(capacity[0]);
            dev->sector_size = __builtin_bswap32(capacity[1]);
            dev->read_only = true;
            return dev->sector_size == 2048 && dev->sector_count <= UINT32_MAX;
        }
        return false;
    }
    if (!command(disk, 0xec, 0, 512, false) || !(id[83] & (1 << 10)))
        return false;
    memcpy(&dev->sector_count, id + 100, 8);
    dev->sector_size = 512;
    if ((id[106] & 0xd000) == 0x5000) {
        if (id[118] || id[117] != 2048)
            return false;
        dev->sector_size = 4096;
    }
    dev->write = write_blocks;
    dev->flush = flush;
    return dev->sector_count && dev->sector_count <= (1ULL << 48);
}

static void poll_optical(void *context)
{
    port_t *disk = context;
    block_device_t *dev = &disk->device;
    if (dev->protected_disk || dev->busy || !(disk->regs[CMD] & START))
        return;
    if (dev->registration && !dev->removed) {
        if (!command(disk, 0x25, 0, 8, false) && !dev->removed)
            block_remove(dev);
        return;
    }
    if (dev->refs)
        return;
    dev->removed = false;
    dev->media_pending = true;
    dev->registration = 0;
    if (identify(disk))
        block_device_register(dev);
}

static void probe_port(volatile uint32_t *p)
{
    static unsigned next;
    if ((p[SSTS] & 15) != 3 || !stop(p))
        return;
    port_t *disk = kcalloc(1, sizeof(*disk));
    if (!disk || !dma_alloc(&disk->dma, DATA_OFFSET + PAGE_SIZE)) {
        kfree(disk);
        return;
    }
    dma_zero(&disk->dma);
    disk->regs = p;
    p[IE] = 0;
    p[CLB] = disk->dma.phys;
    p[CLBU] = p[FBU] = 0;
    p[FB] = disk->dma.phys + FIS_OFFSET;
    p[CMD] |= FIS_ENABLE;
    disk->packet = p[SIG] == 0xeb140101;
    p[CMD] |= START | (disk->packet ? 1u << 24 : 0);
    block_device_t *dev = &disk->device;
    ksnprintf(dev->name, sizeof(dev->name), "ahci%u", next);
    if (disk->packet) {
        next++;
        block_monitor(&disk->monitor, poll_optical, disk);
        klog("[ahci] optical drive %s\n", dev->name);
        if (identify(disk) && block_device_register(dev))
            klog("[ahci] %s ATAPI: %llu x %u\n", dev->name, dev->sector_count, dev->sector_size);
        return;
    }
    if (p[SIG] != 0x101 || !identify(disk) ||
        !block_device_register(dev)) {
        klog("[ahci] unsupported or empty port, signature %08x\n", p[SIG]);
        if (stop(p))
            dma_free(&disk->dma);
        kfree(disk);
        return;
    }
    next++;
    klog("[ahci] %s SATA: %llu x %u\n", dev->name, dev->sector_count, dev->sector_size);
}

static bool match(const kernel_device_t *dev)
{
    const pci_device_t *pci = dev->bus_data;
    return pci->class_code == 1 && pci->subclass == 6 && pci->prog_if == 1;
}

static bool probe(kernel_device_t *dev)
{
    const pci_device_t *pci = dev->bus_data;
    volatile uint32_t *hba = pci_mmio(pci, 5, 0x1100);
    if (!hba || !pci_enable_bus_master(pci))
        return false;
    if (hba[9] & 1) { /* BIOS/OS handoff */
        hba[10] |= 2;
        for (unsigned i = 0; i < 200 && (hba[10] & 0x11); i++)
            timer_sleep(10);
        if (hba[10] & 0x11)
            return false;
    }
    hba[1] = (hba[1] | (1u << 31)) & ~2u;
    for (unsigned i = 0; i < 32; i++)
        if (hba[3] & (1u << i))
            probe_port(hba + 64 + i * 32);
    return true;
}

static kernel_driver_t ahci_driver = {
    .name = "ahci", .bus = DEVICE_BUS_PCI, .match = match, .probe = probe
};
REGISTER_DRIVER(ahci_driver);
