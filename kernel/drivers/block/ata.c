/*
 * Polling ATA PIO driver.
 *
 * Keep firmware channel modes. Native and compatibility channels share the
 * same LBA28/LBA48 disk and packet PIO engines, without bus mastering or IRQs.
 */

#include "ata.h"
#include <ciel/fs/block.h>
#include <ciel/device/driver.h>
#include <arch/io.h>
#include <arch/platform.h>
#include <ciel/kernel.h>
#include <ciel/lib/printf.h>
#include <ciel/lib/string.h>
#include <ciel/mm/heap.h>

typedef struct {
    uint16_t io;
    uint16_t control;
    uint8_t  slave;
} ata_position_t;

typedef struct {
    ata_position_t position;
    uint64_t       sectors;
    unsigned       multiple;
    unsigned       index;
    block_device_t device;
    block_monitor_t monitor;
} ata_disk_t;

static ata_disk_t *channels[8];
static bool pci_ide;
struct {
    uint32_t cycles, commands, sectors;
} optical_stats;

static uint8_t ata_status(const ata_disk_t *disk)
{
    return inb((uint16_t)(disk->position.io + ATA_REG_STATUS));
}

static bool ata_wait(const ata_disk_t *disk, bool data_request)
{
    /* A host flush can outlast a million port reads. Count hardware
     * timer reloads even with IRQs masked, keeping a stuck-clock bound. */
    unsigned previous = 0, ticks = 0;
    for (uint32_t i = 0; i < 64 * ATA_TIMEOUT; i++) {
        uint8_t status = ata_status(disk);
        if (status == 0xff)
            return false;
        if ((i & 127) == 127) {
            unsigned phase = timer_phase_us();
            if (phase < previous && ++ticks >= 3000)
                break;
            previous = phase;
        }
        if (status & ATA_STATUS_BSY)
            continue;
        if (status & ATA_STATUS_ERR)
            return false;
        if (status & ATA_STATUS_DF)
            return false;
        if (!data_request || (status & ATA_STATUS_DRQ))
            return true;
        if (i >= ATA_TIMEOUT)
            break;
    }
    klog("[ata ] ata%u timed out waiting for %s, status=%02x\n",
         disk->index, data_request ? "data" : "completion", ata_status(disk));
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

    uint16_t identify[256];
    insw(io + ATA_REG_DATA, identify, ARRAY_SIZE(identify));

    /* QEMU and real ATA disks expose LBA28 support in word 49. */
    if (!(identify[49] & (1u << 9)))
        return false;
    disk->sectors = ((uint32_t)identify[61] << 16) | identify[60];
    if ((identify[106] & 0xd000) == 0x5000)
        return false; /* PIO here transfers exactly 256 words. */
    if ((identify[83] & 0xc400) == 0x4400) {
        uint64_t sectors;
        memcpy(&sectors, identify + 100, sizeof(sectors));
        if (!sectors || sectors > (1ULL << 48))
            return false;
        disk->sectors = sectors;
    } else if (disk->sectors > 0x10000000u)
        return false;
    /* One 4 KiB transfer per DRQ when supported. Never assume the BIOS
     * has enabled multiple mode or left it at a particular block size. */
    if ((identify[47] & 0xff) >= 8 && ata_wait(disk, false)) {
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
    unsigned i = disk->index;
    block_device_t *dev = &disk->device;
    if (dev->protected_disk || dev->busy || channels[i / 2][(i ^ 1) & 1].device.busy)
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
    return sectors && lba < disk->sectors && sectors <= disk->sectors - lba;
}

/* ATA-6 writes the high task file first. Never truncate a request that
 * straddles the last LBA28 sector. */
static bool ata_address(const ata_disk_t *disk, uint64_t lba, unsigned count)
{
    uint16_t io = disk->position.io;
    bool extended = lba + count > 0x10000000u;
    ata_select(disk, extended ? 0 : lba);
    if (extended) {
        outb(io + ATA_REG_FEATURES, 0);
        outb(io + ATA_REG_SECTOR_COUNT, 0);
        outb(io + ATA_REG_LBA0, lba >> 24);
        outb(io + ATA_REG_LBA1, lba >> 32);
        outb(io + ATA_REG_LBA2, lba >> 40);
    }
    outb(io + ATA_REG_FEATURES, 0);
    outb(io + ATA_REG_SECTOR_COUNT, count);
    outb(io + ATA_REG_LBA0, lba);
    outb(io + ATA_REG_LBA1, lba >> 8);
    outb(io + ATA_REG_LBA2, lba >> 16);
    return extended;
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
        bool extended = ata_address(disk, lba, batch);
        uint16_t io = disk->position.io;
        unsigned group = !extended && disk->multiple && batch >= disk->multiple ? disk->multiple : 1;
        outb(io + ATA_REG_COMMAND, extended ? ATA_CMD_READ_EXT :
             group > 1 ? ATA_CMD_READ_MULTIPLE : ATA_CMD_READ_PIO);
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
        bool extended = ata_address(disk, lba++, 1);
        uint16_t io = disk->position.io;
        outb(io + ATA_REG_COMMAND, extended ? ATA_CMD_WRITE_EXT : ATA_CMD_WRITE_PIO);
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

static bool scan_channel(unsigned slot, uint16_t io, uint16_t control,
                         unsigned targets, const char *name, bool mask_irq)
{
    unsigned count = 0;
    bool monitored = false;
    if (!targets)
        return false;
    for (unsigned i = 0; i < ARRAY_SIZE(channels); i++) {
        if (!channels[i])
            continue;
        ata_position_t pos = channels[i]->position;
        if (pos.io == io || pos.control == control || (control & ~7u) == pos.io ||
            (pos.control & ~7u) == io)
            return false;
    }
    while (slot < ARRAY_SIZE(channels) && channels[slot])
        slot += 2;
    if (slot >= ARRAY_SIZE(channels))
        return false;
    ata_disk_t *pair = kcalloc(2, sizeof(*pair));
    if (!pair)
        return false;
    channels[slot] = pair;
    for (unsigned slave = 0; slave < 2; slave++) {
        unsigned i = 2 * slot + slave;
        ata_disk_t *disk = pair + slave;
        disk->index = i;
        disk->position = (ata_position_t){io, control, slave};
        if (!(targets & (1u << slave)))
            continue;
        if (mask_irq) {
            /* SiI3114 shadows the control port using the device select bit. */
            outb(io + ATA_REG_DRIVE, 0xa0 | (slave << 4));
            io_wait();
            outb(control, 2);
        }
        block_device_t *device = &disk->device;
        if (!ata_identify(disk)) {
            unsigned io = disk->position.io;
            if (inb(io + 4) != 0x14 || inb(io + 5) != 0xeb)
                continue;
            block_monitor(&disk->monitor, poll_optical, disk);
            monitored = true;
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
        klog("[ata ] %s: %llu sectors (%llu MiB)\n", device->name,
             (unsigned long long)disk->sectors, (unsigned long long)(disk->sectors / 2048));
        if (block_device_register(device))
            count++;
    }
    klog("[ata ] %s PIO %04x/%04x: %u disk(s)\n", name, io, control, count);
    if (!count && !monitored) {
        channels[slot] = NULL;
        kfree(pair);
        return false;
    }
    return true;
}

static bool channel(const pci_device_t *p, unsigned secondary)
{
    uint16_t io, control;
    uint32_t cmd = 0, ctl = 0;
    bool native = p && (p->prog_if & (1u << (2 * secondary)));
    if (native) {
        unsigned offset = 0x10 + 8 * secondary;
        cmd = pci_config_read32(p->bus, p->slot, p->func, offset);
        ctl = pci_config_read32(p->bus, p->slot, p->func, offset + 4);
    }
    return ata_ports(p ? p->prog_if : 0, secondary, cmd, ctl, &io, &control) &&
           scan_channel(secondary, io, control, 3, native ? "native" : "legacy", p != NULL);
}

static bool vt6421_match(const kernel_device_t *dev)
{
    const pci_device_t *p = dev->bus_data;
    return p->vendor_id == 0x1106 && p->device_id == 0x3249 && p->revision == 0x80 &&
           !p->func && !(p->header_type & 0x7f) && p->class_code == 1 &&
           p->subclass == 1 && p->prog_if == 0x8f;
}

static bool vt6421_probe(kernel_device_t *dev)
{
    const pci_device_t *p = dev->bus_data;
    if (!(p->command & 1))
        return false;
    uint32_t scr = pci_config_read32(p->bus, p->slot, p->func, 0x24);
    if (scr < 128 || scr > 0xffff || (scr & 127) != 1)
        return false;
    unsigned enabled = pci_config_read8(p->bus, p->slot, p->func, 0x40);
    unsigned native = pci_config_read8(p->bus, p->slot, p->func, 0x42);
    bool found = false;
    for (unsigned i = 0; i < 2; i++) {
        /* VT6421A rev 1.0 pp. 12-13: BAR0 and BAR1 each contain a
         * complete 16-byte channel, not a PCI IDE command/control pair. */
        uint32_t bar = pci_config_read32(p->bus, p->slot, p->func, 0x10 + 4 * i);
        if (!(enabled & (2 >> i)) || !(native & (128 >> i)) ||
            bar < 16 || bar > 0xffff || (bar & 15) != 1 || (bar >> 7) == (scr >> 7))
            continue;
        if ((inl(scr - 1 + 64 * i) & 0xfff) != 0x113)
            continue; /* active Gen1 link, no PHY reset or RAID assembly */
        uint16_t io = bar - 1;
        found |= scan_channel(i, io, io + 10, 1, "VT6421A", true);
    }
    return found;
}

static bool sil_match(const kernel_device_t *dev)
{
    const pci_device_t *p = dev->bus_data;
    return p->vendor_id == 0x1095 && !(p->header_type & 0x7f) &&
           p->class_code == 1 && p->subclass == 0x80 && !p->prog_if &&
           ((p->device_id == 0x3112 && (p->revision == 1 || p->revision == 2)) ||
            (p->device_id == 0x3114 && p->revision == 2));
}

static bool sil_probe(kernel_device_t *dev)
{
    const pci_device_t *p = dev->bus_data;
    bool four = p->device_id == 0x3114;
    if ((p->command & 3) != 3)
        return false;
    volatile uint32_t *regs = pci_mmio(p, 5, four ? 1024 : 512);
    if (!regs || (four && (regs[0x200 / 4] & 2)))
        return false; /* do not switch a live four-channel controller */
    bool found = false;
    for (unsigned i = 0; i < 2; i++) {
        uint16_t io, control;
        unsigned offset = 0x10 + i * 8;
        uint32_t cmd = pci_config_read32(p->bus, p->slot, p->func, offset);
        uint32_t ctl = pci_config_read32(p->bus, p->slot, p->func, offset + 4);
        if (!ata_ports(5, i, cmd, ctl, &io, &control))
            continue;
        /* SiI-DS-0103-D: ports 2/3 share 0/1 task files as slaves. */
        unsigned status = (0x104 + i * 0x80) / 4;
        unsigned targets = (regs[status] & 0xfff) == 0x113;
        if (four && (regs[status + 0x200 / 4] & 0xfff) == 0x113)
            targets |= 2;
        found |= scan_channel(i, io, control, targets, four ? "SiI3114" : "SiI3112A", true);
    }
    return found;
}

static bool ck804_sata(const pci_device_t *p)
{
    return p->device_id == 0x0054 || p->device_id == 0x0055;
}

static bool nv_sata(const pci_device_t *p)
{
    return p->vendor_id == 0x10de &&
           (p->device_id == 0x00e3 || p->device_id == 0x00ee || ck804_sata(p));
}

static bool nv_match(const kernel_device_t *dev)
{
    const pci_device_t *p = dev->bus_data;
    return nv_sata(p) && !p->func && !(p->header_type & 0x7f) &&
           p->class_code == 1 && p->subclass == 1 && p->prog_if == 0x85 &&
           p->revision == (ck804_sata(p) ? 0xa3 : 0xa2);
}

static bool nv_probe(kernel_device_t *dev)
{
    const pci_device_t *p = dev->bus_data;
    bool ck804 = ck804_sata(p);
    volatile uint32_t *scr = NULL;
    pci_ide = true;
    if (!(p->command & 1))
        return false;

    /* Validate all decoders before any task-file access. BAR5 is port
     * space on nForce3, but a 4 KiB memory window on CK804. */
    static const uint8_t widths[] = {8, 4, 8, 4, 16, 128};
    uint16_t ports[6] = {0};
    for (unsigned i = 0; i < (ck804 ? 5u : 6u); i++) {
        uint32_t raw = pci_config_read32(p->bus, p->slot, p->func, 0x10 + i * 4);
        if (raw < 0x400 || raw > 0xffff || (raw & (widths[i] - 1)) != 1)
            return false;
        ports[i] = raw - 1;
        for (unsigned j = 0; j < i; j++)
            if (ports[i] < ports[j] + widths[j] && ports[j] < ports[i] + widths[i])
                return false;
    }
    if (ck804) {
        /* CFG_20: require SATA space already enabled, both ADMA and
         * posted write buffers off. Never switch a running controller. */
        uint32_t cfg = pci_config_read32(p->bus, p->slot, p->func, 0x50);
        if (!(p->command & 2) || (cfg & 0x35004) != 4 ||
            (pci_config_read32(p->bus, p->slot, p->func, 0x24) & 0xfff))
            return false;
        scr = pci_mmio(p, 5, 4096);
        if (!scr)
            return false;
    }
    bool found = false;
    for (unsigned i = 0; i < 2; i++) {
        uint16_t bm = ports[4] + i * 8;
        if ((inb(bm) | inb(bm + 2)) & 1)
            continue; /* firmware still owns the bus-master engine */
        unsigned link = (scr ? scr[i * 16] : inl(ports[5] + i * 64)) & 0xfff;
        if (link != 0x113 && !(ck804 && link == 0x123))
            continue;
        found |= scan_channel(i, ports[2 * i], ports[2 * i + 1] + 2,
                              1, ck804 ? "CK804" : "nForce3", true);
    }
    return found;
}

static bool match(const kernel_device_t *dev)
{
    const pci_device_t *p = dev->bus_data;
    return p->class_code == 1 && p->subclass == 1 && !(p->header_type & 0x7f) &&
           !(p->vendor_id == 0x1106 && p->device_id == 0x3249) && !nv_sata(p);
}

static bool probe(kernel_device_t *dev)
{
    const pci_device_t *p = dev->bus_data;
    pci_ide = true;
    if (!(p->command & 1))
        return false; /* do not turn on a disabled legacy decoder */
    bool primary = channel(p, 0);
    return channel(p, 1) || primary;
}

static void legacy(void)
{
    if (!pci_ide) {
        channel(NULL, 0);
        channel(NULL, 1);
    }
}

static kernel_driver_t ide_driver = {
    .name = "pci-ide", .bus = DEVICE_BUS_PCI, .match = match, .probe = probe
};
REGISTER_DRIVER(ide_driver);
static kernel_driver_t vt6421_driver = {
    .name = "vt6421", .bus = DEVICE_BUS_PCI, .match = vt6421_match, .probe = vt6421_probe
};
static kernel_driver_t sil_driver = {
    .name = "sata-sil", .bus = DEVICE_BUS_PCI, .match = sil_match, .probe = sil_probe
};
static kernel_driver_t nv_driver = {
    .name = "sata-nv", .bus = DEVICE_BUS_PCI, .match = nv_match, .probe = nv_probe
};
REGISTER_DRIVER(vt6421_driver);
REGISTER_DRIVER(sil_driver);
REGISTER_DRIVER(nv_driver);
INITCALL(INIT_HOST, legacy);
