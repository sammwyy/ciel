/*
 * Polling ATA PIO driver.
 *
 * This deliberately starts with the small, well-defined legacy IDE path used
 * by QEMU's `-drive if=ide` devices. It supports ATA disks with 28-bit LBA,
 * 512-byte sectors, and no DMA or interrupts. The block layer above it keeps
 * FAT and future filesystems independent from the transport.
 */

#include "ata.h"
#include <ciel/fs/block.h>
#include <ciel/device/driver.h>
#include <arch/io.h>
#include <arch/platform.h>
#include <ciel/kernel.h>
#include <ciel/lib/printf.h>
#include <ciel/lib/string.h>

typedef struct {
    uint16_t io;
    uint16_t control;
    uint8_t  slave;
} ata_position_t;

typedef struct {
    ata_position_t position;
    uint32_t       sectors;
    unsigned       multiple;
    uint16_t       identify[256];
    block_monitor_t monitor;
} ata_disk_t;

static const ata_position_t positions[ATA_MAX_DEVICES] = {
    { ATA_PRIMARY_IO,   ATA_PRIMARY_CONTROL,   0 },
    { ATA_PRIMARY_IO,   ATA_PRIMARY_CONTROL,   1 },
    { ATA_SECONDARY_IO, ATA_SECONDARY_CONTROL, 0 },
    { ATA_SECONDARY_IO, ATA_SECONDARY_CONTROL, 1 },
};

static ata_disk_t      disks[ATA_MAX_DEVICES];
static block_device_t  devices[ATA_MAX_DEVICES];
struct {
    uint32_t cycles, commands, sectors;
} optical_stats;

static uint8_t ata_status(const ata_disk_t *disk)
{
    return inb((uint16_t)(disk->position.io + ATA_REG_STATUS));
}

static bool ata_wait(const ata_disk_t *disk, bool data_request)
{
    for (uint32_t i = 0; i < ATA_TIMEOUT; i++) {
        uint8_t status = ata_status(disk);
        if (status & ATA_STATUS_BSY)
            continue;
        if (status & ATA_STATUS_ERR)
            return false;
        if (status & ATA_STATUS_DF)
            return false;
        if (!(status & ATA_STATUS_BSY) &&
            (!data_request || (status & ATA_STATUS_DRQ)))
            return true;
    }
    return false;
}

static void ata_select(const ata_disk_t *disk, uint32_t lba)
{
    outb((uint16_t)(disk->position.io + ATA_REG_DRIVE),
         (uint8_t)(0xE0 | (disk->position.slave << 4) | ((lba >> 24) & 0x0F)));
    io_wait();
}

static bool ata_identify(ata_disk_t *disk)
{
    uint16_t io = disk->position.io;
    outb((uint16_t)(io + ATA_REG_DRIVE),
         (uint8_t)(0xA0 | (disk->position.slave << 4)));
    io_wait();
    outb((uint16_t)(io + ATA_REG_SECTOR_COUNT), 0);
    outb((uint16_t)(io + ATA_REG_LBA0), 0);
    outb((uint16_t)(io + ATA_REG_LBA1), 0);
    outb((uint16_t)(io + ATA_REG_LBA2), 0);
    outb((uint16_t)(io + ATA_REG_COMMAND), ATA_CMD_IDENTIFY);

    uint8_t status = inb((uint16_t)(io + ATA_REG_STATUS));
    if (status == 0)
        return false;
    if (!ata_wait(disk, true))
        return false;

    insw(io + ATA_REG_DATA, disk->identify, ARRAY_SIZE(disk->identify));

    /* QEMU and real ATA disks expose LBA28 support in word 49. */
    if (!(disk->identify[49] & (1u << 9)))
        return false;
    disk->sectors = ((uint32_t)disk->identify[61] << 16) |
                    disk->identify[60];
    if ((disk->identify[106] & 0xd000) == 0x5000)
        return false; /* LBA28 PIO here transfers exactly 256 words. */
    if (disk->sectors > 0x10000000u)
        disk->sectors = 0x10000000u;
    /* One 4 KiB transfer per DRQ when supported. Never assume the BIOS
     * has enabled multiple mode or left it at a particular block size. */
    if ((disk->identify[47] & 0xff) >= 8 && ata_wait(disk, false)) {
        outb(io + ATA_REG_SECTOR_COUNT, 8);
        outb(io + ATA_REG_COMMAND, ATA_CMD_SET_MULTIPLE);
        io_wait();
        if (ata_wait(disk, false))
            disk->multiple = 8;
    }
    return disk->sectors != 0;
}

/* Packet PIO. Do not rely on PIT interrupts: VFS reads can run inside a
 * syscall. Each phase must agree with the requested direction and size. */
static bool packet(ata_disk_t *disk, uint8_t opcode, uint32_t lba,
                   uint8_t *out, unsigned length)
{
    uint16_t io = disk->position.io;
    uint8_t cmd[12] = { opcode, 0, lba >> 24, lba >> 16, lba >> 8, lba };
    if (opcode == 0x28)
        cmd[8] = length / 2048;
    if (opcode == 3)
        cmd[4] = length;
    outb(io + 6, 0xa0 | (disk->position.slave << 4));
    for (unsigned i = 0; i < 4; i++)
        inb(disk->position.control);
    outb(io + 1, 0);
    outb(io + 4, length);
    outb(io + 5, length >> 8);
    outb(io + 7, 0xa0);
    if (!ata_wait(disk, true) || (inb(io + 2) & 3) != 1)
        return false;
    for (unsigned i = 0; i < sizeof(cmd); i += 2)
        outw(io, cmd[i] | cmd[i + 1] << 8);
    while (length) {
        if (!ata_wait(disk, true) || (inb(io + 2) & 3) != 2)
            return false;
        unsigned n = inb(io + 4) | inb(io + 5) << 8;
        if (!n || n > length || n % 2)
            return false;
        length -= n;
        insw(io, out, n / 2);
        out += n;
    }
    return ata_wait(disk, false) && !(ata_status(disk) & ATA_STATUS_DRQ);
}

static bool optical_read(block_device_t *dev, uint64_t lba, void *buffer, uint32_t count)
{
    uint8_t *out = buffer;
    if (lba >= dev->sector_count || count > dev->sector_count - lba)
        return false;
    while (count) {
        /* Keep the PIO byte count below 64 KiB and bound each command. */
        unsigned sectors = MIN(count, 8u);
        uint32_t begin = arch_cycle_sample();
        if (!packet(dev->private_data, 0x28, lba, out, sectors * 2048)) {
            block_remove(dev);
            return false;
        }
        optical_stats.cycles += arch_cycle_sample() - begin;
        optical_stats.commands++;
        optical_stats.sectors += sectors;
        lba += sectors;
        count -= sectors;
        out += sectors * 2048;
    }
    return true;
}

static bool optical_probe(ata_disk_t *disk, block_device_t *dev, unsigned index)
{
    uint8_t cap[8];
    for (unsigned i = 0; i < 3; i++) {
        if (!packet(disk, 0x25, 0, cap, sizeof(cap))) {
            uint8_t sense[18];
            packet(disk, 3, 0, sense, sizeof(sense));
            continue;
        }
        if (cap[4] || cap[5] || cap[6] != 8 || cap[7])
            return false;
        dev->sector_count = 1ULL + ((uint32_t)cap[0] << 24 | cap[1] << 16 |
                                    cap[2] << 8 | cap[3]);
        dev->sector_size = 2048;
        dev->read_only = true;
        dev->read = optical_read;
        dev->private_data = disk;
        ksnprintf(dev->name, sizeof(dev->name), "atapi%u", index);
        return true;
    }
    return false;
}

static void poll_optical(void *context)
{
    ata_disk_t *disk = context;
    unsigned i = disk - disks;
    block_device_t *dev = devices + i;
    if (dev->protected_disk || dev->busy || devices[i ^ 1].busy)
        return;
    if (dev->registration && !dev->removed) {
        uint8_t cap[8];
        if (!packet(disk, 0x25, 0, cap, sizeof(cap)))
            block_remove(dev);
        return;
    }
    if (dev->refs)
        return;
    *dev = (block_device_t){.media_pending = true};
    if (optical_probe(disk, dev, i))
        block_device_register(dev);
}

static bool ata_bounds(const ata_disk_t *disk, uint64_t lba, uint32_t sectors)
{
    return lba <= UINT32_MAX && sectors != 0 &&
           lba + sectors <= disk->sectors && lba + sectors > lba;
}

static bool ata_read(block_device_t *device, uint64_t lba, void *buffer,
                     uint32_t sectors)
{
    ata_disk_t *disk = device ? device->private_data : NULL;
    if (!disk || !buffer || !ata_bounds(disk, lba, sectors))
        return false;

    uint8_t *out = buffer;
    while (sectors) {
        unsigned batch = sectors > 255 ? 255 : sectors;
        uint32_t sector = (uint32_t)lba;
        ata_select(disk, sector);
        uint16_t io = disk->position.io;
        outb((uint16_t)(io + ATA_REG_FEATURES), 0);
        outb((uint16_t)(io + ATA_REG_SECTOR_COUNT), batch);
        outb((uint16_t)(io + ATA_REG_LBA0), (uint8_t)sector);
        outb((uint16_t)(io + ATA_REG_LBA1), (uint8_t)(sector >> 8));
        outb((uint16_t)(io + ATA_REG_LBA2), (uint8_t)(sector >> 16));
        unsigned group = disk->multiple && batch >= disk->multiple ? disk->multiple : 1;
        outb(io + ATA_REG_COMMAND, group > 1 ? ATA_CMD_READ_MULTIPLE : ATA_CMD_READ_PIO);
        for (unsigned i = 0; i < batch; i += group) {
            if (!ata_wait(disk, true))
                return false;
            unsigned bytes = MIN(group, batch - i) * BLOCK_SECTOR_SIZE;
            insw(io + ATA_REG_DATA, out, bytes / 2);
            out += bytes;
        }
        sectors -= batch;
        lba += batch;
    }
    return true;
}

static bool ata_flush(block_device_t *device)
{
    ata_disk_t *disk = device->private_data;
    ata_select(disk, 0);
    outb(disk->position.io + ATA_REG_COMMAND, ATA_CMD_CACHE_FLUSH);
    return ata_wait(disk, false);
}

static bool ata_write(block_device_t *device, uint64_t lba, const void *buffer,
                      uint32_t sectors)
{
    ata_disk_t *disk = device ? device->private_data : NULL;
    if (!disk || !buffer || !ata_bounds(disk, lba, sectors))
        return false;

    const uint8_t *in = buffer;
    while (sectors--) {
        uint32_t sector = (uint32_t)lba++;
        ata_select(disk, sector);
        uint16_t io = disk->position.io;
        outb((uint16_t)(io + ATA_REG_FEATURES), 0);
        outb((uint16_t)(io + ATA_REG_SECTOR_COUNT), 1);
        outb((uint16_t)(io + ATA_REG_LBA0), (uint8_t)sector);
        outb((uint16_t)(io + ATA_REG_LBA1), (uint8_t)(sector >> 8));
        outb((uint16_t)(io + ATA_REG_LBA2), (uint8_t)(sector >> 16));
        outb((uint16_t)(io + ATA_REG_COMMAND), ATA_CMD_WRITE_PIO);
        if (!ata_wait(disk, true))
            return false;
        for (size_t i = 0; i < BLOCK_SECTOR_SIZE / 2; i++)
            outw(io + ATA_REG_DATA, ((const uint16_t *)in)[i]);
        if (!ata_wait(disk, false))
            return false;
        in += BLOCK_SECTOR_SIZE;
    }
    return true;
}

static void ata_pio_init(void)
{
    size_t count = 0;
    memset(disks, 0, sizeof(disks));
    memset(devices, 0, sizeof(devices));

    for (size_t i = 0; i < ARRAY_SIZE(positions); i++) {
        ata_disk_t *disk = &disks[i];
        disk->position = positions[i];
        block_device_t *device = &devices[i];
        if (!ata_identify(disk)) {
            unsigned io = disk->position.io;
            if (inb(io + 4) != 0x14 || inb(io + 5) != 0xeb)
                continue;
            block_monitor(&disk->monitor, poll_optical, disk);
            klog("[ata ] optical drive atapi%u\n", (unsigned)i);
            if (optical_probe(disk, device, i) && block_device_register(device))
                count++;
            continue;
        }
        ksnprintf(device->name, sizeof(device->name), "ata%u", (uint32_t)i);
        device->sector_count = disk->sectors;
        device->sector_size = BLOCK_SECTOR_SIZE;
        device->read_only = false;
        device->private_data = disk;
        device->read = ata_read;
        device->write = ata_write;
        device->flush = ata_flush;
        klog("[ata ] %s: %u sectors (%u MiB)\n", device->name,
             disk->sectors, disk->sectors / 2048);
        if (block_device_register(device))
            count++;
    }
    klog("[ata ] %u disk(s) detected (PIO)\n", (unsigned)count);
}

INITCALL(INIT_LEGACY, ata_pio_init);
