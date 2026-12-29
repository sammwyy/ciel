/* Ensoniq AudioPCI: DAC2, stereo S16, cyclic DMA without interrupts. */
#include <ciel/audio/output.h>
#include <arch/io.h>
#include <arch/platform.h>

enum {
    CONTROL = 0, STATUS = 4, PAGE = 0x0c, SRC = 0x10, AK4531 = 0x10, CODEC = 0x14,
    LEGACY = 0x18, SERIAL = 0x20, COUNT = 0x28, FRAME = 0x38, SIZE = 0x3c,
    DAC2 = 1 << 5, SYNC_RESET = 1 << 14, CODEC_BUSY = 1 << 30,
    SRC_BUSY = 1 << 23, SRC_DISABLE = 1 << 22, SRC_WRITE = 1 << 24,
    SRC_MUX = 1 << 16, SRC_STATE = SRC_BUSY | (7 << 16),
    DAC2_STEREO16 = (2 << 19) | (3 << 2)
};

static uint16_t io;
static uint32_t control;
static dma_buffer_t memory;

static bool wait_for(unsigned port, uint32_t mask, uint32_t value)
{
    for (unsigned i = 0; i < 4096; i++)
        if ((inl(io + port) & mask) == value)
            return true;
    return false;
}

static bool mixer(unsigned reg, uint16_t value)
{
    if (!wait_for(CODEC, CODEC_BUSY, 0) || !wait_for(SRC, SRC_BUSY, 0))
        return false;
    /* Expose the AC-link safe slot. Virtual codecs may not model the
     * intervening clock states, so bound both waits independently. */
    outl(io + SRC, SRC_MUX);
    wait_for(SRC, SRC_STATE, 0);
    wait_for(SRC, SRC_STATE, SRC_MUX);
    outl(io + CODEC, (reg << 16) | value);
    outl(io + SRC, 0);
    return wait_for(CODEC, CODEC_BUSY, 0);
}

static bool setup_1371(void)
{
    outl(io + LEGACY, 0);
    outl(io + CONTROL, SYNC_RESET);
    timer_sleep(2);
    outl(io + CONTROL, 0);
    timer_sleep(2);
    /* Initialize converter RAM before starting the AC-link. At 48 kHz
     * both DACs have an integral step of 16 and no fractional phase. */
    outl(io + SRC, SRC_DISABLE);
    for (unsigned i = 0; i < 128; i++) {
        unsigned value = 0;
        if (i == 0x70 || i == 0x74)
            value = 16 << 4;
        if (i == 0x71 || i == 0x75)
            value = 16 << 10;
        if (i >= 0x7c)
            value = 1 << 12; /* unity DAC gain */
        if (!wait_for(SRC, SRC_BUSY, 0))
            return false;
        outl(io + SRC, SRC_DISABLE | SRC_WRITE | (i << 25) | value);
    }
    if (!wait_for(SRC, SRC_BUSY, 0))
        return false;
    outl(io + SRC, 0);
    if (!mixer(0, 0))
        return false;
    timer_sleep(10);
    /* Power up, then unmute master, headphone and PCM output. */
    return mixer(0x26, 0) && mixer(0x02, 0) && mixer(0x04, 0) && mixer(0x18, 0x0808);
}

static bool setup_1370(void)
{
    /* ES1370 uses an AK4531 mixer, not the ES1371 AC'97 interface. */
    static const uint16_t commands[] = {
        0x1602, 0x1603, 0x1700, 0x0000, 0x0100, 0x0200, 0x0300, 0x110c
    };
    for (unsigned i = 0; i < ARRAY_SIZE(commands); i++) {
        if (!wait_for(STATUS, 1 << 10, 0))
            return false;
        outw(io + AK4531, commands[i]);
        if (i < 2)
            timer_sleep(2);
    }
    return true;
}

static void run(bool enable)
{
    outl(io + CONTROL, control | (enable ? DAC2 : 0));
}

static bool prepare(void)
{
    outl(io + PAGE, 0x0c);
    outl(io + FRAME, memory.phys);
    outl(io + SIZE, PERIOD * PERIODS - 1);
    outl(io + SERIAL, DAC2_STEREO16);
    outl(io + COUNT, PERIOD - 1);
    return (inl(io + SIZE) & 0xffff) == PERIOD * PERIODS - 1;
}

static unsigned position(void)
{
    /* Upper half counts dwords, one per stereo frame. */
    return ((inl(io + SIZE) >> 16) / PERIOD) % PERIODS;
}

static bool es137x_init(kernel_device_t *dev, cyclic_output_t *output)
{
    const pci_device_t *pci = dev->bus_data;
    io = pci_io_bar(pci, 0, 64);
    if (!io || !pci_enable_bus_master(pci))
        return false;
    bool legacy = pci->device_id == 0x5000;
    control = legacy ? (30u << 16) | 2 : 0; /* 1411200 / (30 + 2) = 44100 */
    run(false);
    outl(io + SERIAL, 0);
    if (!(legacy ? setup_1370() : setup_1371())) {
        klog("[audio] AudioPCI codec initialization timed out\n");
        return false;
    }
    if (!dma_alloc(&memory, PERIODS * PAGE_SIZE))
        return false;
    *output = (cyclic_output_t){
        .pcm = memory.virt, .rate = legacy ? 44100 : 48000,
        .prepare = prepare, .run = run, .position = position
    };
    klog("[audio] ES137%u DAC2 at I/O 0x%04x, stereo %u Hz\n",
         legacy ? 0 : 1, io, output->rate);
    return true;
}

static bool es137x_match(const kernel_device_t *dev)
{
    const pci_device_t *pci = dev->bus_data;
    if (pci->vendor_id != 0x1274 || pci->class_code != 4 || pci->subclass != 1)
        return false;
    if (pci->device_id == 0x5000)
        return true;
    if (pci->device_id != 0x1371)
        return false;
    /* Workstation can hang inside the ES1371 DAC2 backend, even during
     * device reset. Do not touch its ports or enable bus mastering. */
    for (size_t i = 0; i < device_count(); i++) {
        const kernel_device_t *d = device_at(i);
        const pci_device_t *p = d->bus_data;
        if (d->bus == DEVICE_BUS_PCI && p && p->vendor_id == 0x15ad) {
            klog("[audio] VMware ES1371 disabled; select HD Audio instead\n");
            return false;
        }
    }
    return true;
}

static bool probe(kernel_device_t *dev)
{
    return audio_attach_cyclic(dev, es137x_init);
}

static kernel_driver_t driver = {
    .name = "audiopci", .bus = DEVICE_BUS_PCI, .match = es137x_match, .probe = probe
};
DEVICE_MODULE(driver, INIT_DRIVERS);
