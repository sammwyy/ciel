/* PCI SDHCI, single-block programmed I/O. Keep the default 1-bit bus and
 * 3.3 V signaling; never issue MMC or SDIO commands to an unknown card. */
#include <arch/platform.h>
#include <ciel/device/driver.h>
#include <ciel/fs/block.h>
#include <ciel/lib/printf.h>
#include <ciel/lib/string.h>
#include <ciel/mm/heap.h>

enum {
    STATE = 0x24, STATUS = 0x30, CLOCK = 0x2c, RESPONSE = 0x10,
    COMPLETE = 1, TRANSFER = 2, CAN_WRITE = 16, CAN_READ = 32,
    REMOVED = 128, ERROR = 0x8000, PRESENT = 1 << 16, WRITABLE = 1 << 19,
    R1 = 0x1a, R2 = 9, R3 = 2, DATA = 32
};

typedef struct {
    volatile uint8_t *regs;
    block_device_t dev;
    block_monitor_t monitor;
    unsigned base_mhz, rca, index;
    bool high_capacity, seen;
} slot_t;

#define REG8(s, off) ((s)->regs[off])
#define REG16(s, off) (*(volatile uint16_t *)((s)->regs + (off)))
#define REG32(s, off) (*(volatile uint32_t *)((s)->regs + (off)))

static bool wait_status(slot_t *s, unsigned mask)
{
    uint64_t until = timer_ticks() + 500;
    for (unsigned n = 0; n < 2000000; n++) {
        unsigned flags = REG32(s, STATUS);
        if (flags & (ERROR | REMOVED))
            break;
        if (flags & mask) {
            REG32(s, STATUS) = mask;
            return true;
        }
        if (!(n & 255) && timer_ticks() >= until)
            break;
    }
    return false;
}

static bool command(slot_t *s, unsigned cmd, uint32_t arg, unsigned type)
{
    for (unsigned i = 0; REG32(s, STATE) & 3; i++)
        if (i >= 200000)
            return false;
    REG32(s, STATUS) = ~(uint32_t)REMOVED;
    REG32(s, 8) = arg;
    REG16(s, 12) = cmd == 17 ? 16 : 0;
    REG16(s, 14) = (cmd << 8) | type;
    return wait_status(s, COMPLETE);
}

static bool clock_rate(slot_t *s, unsigned khz)
{
    unsigned div = 1;
    while (div < 256 && s->base_mhz * 1000 > khz * div)
        div *= 2;
    if (s->base_mhz * 1000 > khz * div)
        return false;
    REG16(s, CLOCK) = 0;
    REG16(s, CLOCK) = ((div / 2) << 8) | 1;
    for (unsigned i = 0; i < 100000; i++)
        if (REG16(s, CLOCK) & 2) {
            REG16(s, CLOCK) |= 4;
            return true;
        }
    return false;
}

static bool ready(block_device_t *d)
{
    slot_t *s = d->private_data;
    for (unsigned i = 0; i < 512; i++) {
        if (!command(s, 13, s->rca, R1))
            return false;
        uint32_t status = REG32(s, RESPONSE);
        if (status & 0xfdffe008u)
            return false;
        if ((status & 0x1f00) == 0x900)
            return true;
    }
    return false;
}

static bool transfer(block_device_t *d, uint64_t lba, void *buffer, unsigned sectors, bool write)
{
    slot_t *s = d->private_data;
    uint8_t *p = buffer;
    if (!p || !sectors || lba >= d->sector_count || sectors > d->sector_count - lba ||
        (write && (d->read_only || !(REG32(s, STATE) & WRITABLE))))
        return false;
    while (sectors--) {
        if (!(REG32(s, STATE) & PRESENT) || (REG32(s, STATUS) & REMOVED))
            return false;
        REG16(s, 4) = 512;
        REG16(s, 6) = 1;
        if (!command(s, write ? 24 : 17, s->high_capacity ? lba : lba * 512, R1 | DATA) ||
            (REG32(s, RESPONSE) & 0xfdffe008u) || !wait_status(s, write ? CAN_WRITE : CAN_READ))
            return false;
        for (unsigned i = 0; i < 128; i++, p += 4) {
            uint32_t word;
            if (write) {
                memcpy(&word, p, 4);
                REG32(s, 32) = word;
            } else {
                word = REG32(s, 32);
                memcpy(p, &word, 4);
            }
        }
        if (!wait_status(s, TRANSFER) || (write && !ready(d)))
            return false;
        lba++;
    }
    return true;
}

static bool read_blocks(block_device_t *d, uint64_t lba, void *p, uint32_t n)
{
    return transfer(d, lba, p, n, false);
}

static bool write_blocks(block_device_t *d, uint64_t lba, const void *p, uint32_t n)
{
    return transfer(d, lba, (void *)p, n, true);
}

static bool insert(slot_t *s, bool live)
{
    REG8(s, 0x2f) = 1;
    for (unsigned i = 0; REG8(s, 0x2f); i++)
        if (i >= 100000)
            return false;
    REG32(s, 0x34) = UINT32_MAX;
    REG32(s, STATUS) = UINT32_MAX;
    REG8(s, 0x2e) = 14;
    REG8(s, 0x29) = 0x0f;
    if (!clock_rate(s, 400))
        return false;
    timer_sleep(5);
    if (!command(s, 0, 0, 0) || !command(s, 8, 0x1aa, R1) ||
        (REG32(s, RESPONSE) & 0xfff) != 0x1aa)
        return false;
    for (unsigned i = 0; ; i++) {
        if (i >= 100 || !command(s, 55, 0, R1) || !command(s, 41, 0x40300000, R3))
            return false;
        if (REG32(s, RESPONSE) & 0x80000000)
            break;
        timer_sleep(10);
    }
    s->high_capacity = REG32(s, RESPONSE) & (1u << 30);
    if (!command(s, 2, 0, R2) || !command(s, 3, 0, R1))
        return false;
    s->rca = REG32(s, RESPONSE) & 0xffff0000;
    if (!s->rca || !command(s, 9, s->rca, R2))
        return false;
    /* SDHCI omits the CRC byte from the 136-bit CSD response. */
    uint32_t low = REG32(s, 20), high = REG32(s, 24), version = REG32(s, 28) >> 22 & 3;
    uint64_t sectors;
    if (version == 1 && s->high_capacity)
        sectors = (uint64_t)(((low >> 8) & 0x3fffff) + 1) << 10;
    else if (!version && !s->high_capacity) {
        unsigned length = high >> 8 & 15, mult = low >> 7 & 7;
        unsigned size = ((high & 3) << 10) | (low >> 22);
        if (length < 9 || length > 11)
            return false;
        sectors = (uint64_t)(size + 1) << (mult + length - 7);
    } else
        return false;
    if (!command(s, 7, s->rca, R1 | 1) || !clock_rate(s, 25000) ||
        (!s->high_capacity && !command(s, 16, 512, R1)))
        return false;
    s->dev = (block_device_t){.sector_size = 512, .sector_count = sectors, .private_data = s,
        .read = read_blocks, .write = write_blocks, .flush = ready, .media_pending = live,
        .read_only = !(REG32(s, STATE) & WRITABLE)};
    ksnprintf(s->dev.name, sizeof(s->dev.name), "sd%u", s->index);
    if (!ready(&s->dev) || !block_device_register(&s->dev))
        return false;
    klog("[sd  ] %s: %llu sectors%s\n", s->dev.name, sectors, s->dev.read_only ? " (ro)" : "");
    return true;
}

static void scan(slot_t *s, bool live)
{
    if (s->dev.busy)
        return;
    bool present = REG32(s, STATE) & PRESENT;
    if (!present || (REG32(s, STATUS) & REMOVED)) {
        if (s->dev.registration && !s->dev.removed)
            block_remove(&s->dev);
        REG32(s, STATUS) = REMOVED;
        s->seen = false;
    }
    if (present && !s->seen && !s->dev.refs) {
        s->seen = true;
        if (!insert(s, live))
            klog("[sd  ] card initialization failed (cmd %u, status %x)\n",
                 REG16(s, 14) >> 8, REG32(s, STATUS));
    }
}

static void poll(void *context) { scan(context, true); }

static bool match(const kernel_device_t *dev)
{
    const pci_device_t *pci = dev->bus_data;
    return pci->class_code == 8 && pci->subclass == 5 && pci->prog_if <= 1;
}

static bool probe(kernel_device_t *dev)
{
    static unsigned index;
    volatile uint8_t *regs = pci_mmio(dev->bus_data, 0, 256);
    if (!regs)
        return false;
    unsigned cap = *(volatile uint32_t *)(regs + 0x40);
    if (!(cap & (1 << 24)) || !(cap & 0xff00))
        return false;
    slot_t *s = kcalloc(1, sizeof(*s));
    if (!s)
        return false;
    s->base_mhz = cap >> 8 & 255;
    s->index = index++;
    s->regs = regs;
    scan(s, false);
    block_monitor(&s->monitor, poll, s);
    return true;
}

static kernel_driver_t sdhci = {
    .name = "sdhci", .bus = DEVICE_BUS_PCI, .match = match, .probe = probe
};
REGISTER_DRIVER(sdhci);
