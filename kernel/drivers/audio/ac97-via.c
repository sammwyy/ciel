/* VIA function 5: VT82C686 SGD read channel or VT823x DXS channel 0.
 * The common cyclic output converts all input rates to 48 kHz stereo. */
#include <arch/io.h>
#include <arch/platform.h>
#include <ciel/audio/output.h>
#include "ac97.h"

enum {
    STATUS = 0, CONTROL = 1, FORMAT = 2, TABLE = 4, RATE = 8, COUNT = 12, CODEC = 0x80,
    ACTIVE = 128, START = 128, TERMINATE = 64, REPEAT = 32, PAUSE = 8,
    READ = 1 << 23, BUSY = 1 << 24, VALID = 1 << 25, EOL = 1u << 31
};

typedef struct { uint32_t address, count; } entry_t;
static uint16_t io;
static bool dxs, started;
static dma_buffer_t memory;

static bool codec_wait(unsigned mask, unsigned expected, uint16_t *data)
{
    for (unsigned i = 0; i < 10000; i++) {
        unsigned value = inl(io + CODEC);
        if (value != UINT32_MAX && (value & mask) == expected) {
            if (data)
                *data = value;
            return true;
        }
        io_wait();
    }
    return false;
}

static bool write_codec(uint8_t index, uint16_t value)
{
    if (!codec_wait(BUSY, 0, NULL))
        return false;
    outl(io + CODEC, (index << 16) | value);
    return codec_wait(BUSY, 0, NULL);
}

static bool dac_ready(void)
{
    for (unsigned i = 0; i < 100; i++) {
        uint16_t power;
        outl(io + CODEC, READ | (AC97_POWER << 16));
        if (!codec_wait(BUSY | VALID | 0x7f0000, VALID | (AC97_POWER << 16), &power))
            return false;
        if (power != 0xffff && (power & 2))
            return true;
        timer_sleep(1);
    }
    return false;
}

static bool terminate(void)
{
    outb(io + CONTROL, TERMINATE);
    for (unsigned i = 0; i < 10000; i++) {
        if (!(inb(io + STATUS) & ACTIVE)) {
            outb(io + STATUS, 7);
            started = false;
            return true;
        }
        io_wait();
    }
    return false;
}

static bool prepare(void)
{
    if (!terminate())
        return false;
    if (dxs) {
        outw(io + FORMAT, 0); /* both DXS attenuators at 0 dB */
        outl(io + RATE, 0xff3fffff); /* no stop index, stereo S16, 48 kHz */
    } else {
        outb(io + FORMAT, 0xf0); /* restart, FIFO, S16, stereo */
    }
    outl(io + TABLE, memory.phys);
    return true;
}

static void run(bool enable)
{
    unsigned control = dxs ? REPEAT : 0;
    if (enable) {
        outb(io + CONTROL, control | (started ? 0 : START));
        started = true;
    } else if (started) {
        outb(io + CONTROL, control | PAUSE);
    }
}

static unsigned position(void)
{
    if (dxs)
        return (inl(io + COUNT) >> 24) % PERIODS;
    /* 686 advances its table pointer when fetching the current entry. */
    unsigned next = (inl(io + TABLE) - memory.phys) / sizeof(entry_t);
    return (next + PERIODS - 1) % PERIODS;
}

static bool init(kernel_device_t *dev, cyclic_output_t *output)
{
    const pci_device_t *p = dev->bus_data;
    dxs = p->device_id == 0x3059;
    io = pci_io_bar(p, 0, 256);
    if (!io)
        return false;
    uint16_t link = pci_config_read16(p->bus, p->slot, p->func, 0x40);
    /* Don't reset a live AC-link shared with a modem. Select slots 3/4
     * from the 686 read channel or the DXS mixer, not 3D multichannel. */
    pci_config_write16(p->bus, p->slot, p->func, 0x40, dxs ? 0xc000 : 0xc400);
    for (unsigned i = 0; i < 500; i++) {
        if (pci_config_read8(p->bus, p->slot, p->func, 0x40) & 1)
            break;
        timer_sleep(1);
    }
    if (!(pci_config_read8(p->bus, p->slot, p->func, 0x40) & 1) || !terminate() ||
        !dma_alloc(&memory, PAGE_SIZE * (PERIODS + 1)))
        goto fail;
    dma_zero(&memory);
    entry_t *entries = memory.virt;
    for (unsigned i = 0; i < PERIODS; i++) {
        entries[i].address = memory.phys + (i + 1) * PAGE_SIZE;
        entries[i].count = PAGE_SIZE | (i == PERIODS - 1 ? EOL : 0);
    }
    if (!pci_enable_bus_master(p) || !write_codec(AC97_MIXER_RESET, 0) ||
        !dac_ready() || !ac97_enable_output(write_codec))
        goto fail;
    *output = (cyclic_output_t){
        .pcm = (void *)((uint8_t *)memory.virt + PAGE_SIZE), .rate = 48000,
        .prepare = prepare, .run = run, .position = position
    };
    klog("[audio] VIA AC97 %s at %04x, stereo 48000 Hz\n", dxs ? "DXS" : "SGD", io);
    return true;
fail:
    dma_free(&memory);
    pci_config_write16(p->bus, p->slot, p->func, 0x40, link);
    pci_config_write16(p->bus, p->slot, p->func, 4, p->command);
    return false;
}

static bool match(const kernel_device_t *dev)
{
    const pci_device_t *p = dev->bus_data;
    if (p->vendor_id != 0x1106 || p->class_code != 4 || p->subclass != 1 || p->func != 5)
        return false;
    return p->device_id == 0x3058 || (p->device_id == 0x3059 &&
           (p->revision == 0x30 || p->revision == 0x50 || p->revision == 0x60));
}

static bool probe(kernel_device_t *dev)
{
    return audio_attach_cyclic(dev, init);
}

static kernel_driver_t driver = {
    .name = "ac97-via", .bus = DEVICE_BUS_PCI, .match = match, .probe = probe
};
DEVICE_MODULE(driver, INIT_DRIVERS);
