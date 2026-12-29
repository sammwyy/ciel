/* Intel HD Audio: one analog playback path, polled CORB/RIRB and cyclic PCM. */
#include <ciel/audio/output.h>
#include <arch/platform.h>
#include <ciel/mm/dma.h>
#include <ciel/lib/string.h>

#define REG8(off)  (*(volatile uint8_t *)(base + (off)))
#define REG16(off) (*(volatile uint16_t *)(base + (off)))
#define REG32(off) (*(volatile uint32_t *)(base + (off)))

enum {
    CORB = 0x40, RIRB = 0x50, BDL = 3072,
    STEREO_48K_S16 = 0x11, RUN = 2, STREAM_ID = 1
};

static volatile uint8_t *base;
static dma_buffer_t memory;
static unsigned stream, codec, corb_entries, rirb_entries, wp, rp;
static bool timed_out;

static bool wait_byte(unsigned offset, unsigned mask, unsigned value)
{
    for (unsigned i = 0; i < 100000; i++)
        if ((REG8(offset) & mask) == value)
            return true;
    return false;
}

static unsigned ring_size(unsigned reg)
{
    unsigned caps = REG8(reg);
    unsigned bits = caps & 0x40 ? 2 : caps & 0x20 ? 1 : 0;
    REG8(reg) = bits;
    return bits == 2 ? 256 : bits == 1 ? 16 : 2;
}

static uint32_t verb(unsigned node, unsigned op)
{
    if (timed_out)
        return 0;
    uint32_t *commands = memory.virt;
    volatile uint32_t *responses = (void *)(memory.phys + 1024);
    wp = (wp + 1) % corb_entries;
    commands[wp] = (codec << 28) | (node << 20) | op;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    REG16(0x48) = wp;
#ifdef CIEL_HOST
    hda_fetch_command();
#endif
    for (unsigned i = 0; i < 200000; i++) {
        if ((REG16(0x58) & 255) == rp)
            continue;
        rp = (rp + 1) % rirb_entries;
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        REG8(0x5d) = 5;
        if ((responses[2 * rp + 1] & 31) == codec)
            return responses[2 * rp];
    }
    timed_out = true;
    klog("[hda ] codec %u response timeout at node %u verb %x\n", codec, node, op);
    return 0;
}

static uint32_t param(unsigned node, unsigned id)
{
    return verb(node, 0xf0000 | id);
}

static void power(unsigned node)
{
    if (param(node, 9) & (1 << 10))
        verb(node, 0x70500);
}

static void output_amp(unsigned node, unsigned group)
{
    unsigned caps = param(node, 9);
    if (caps & 4) {
        unsigned gain = param(caps & 8 ? node : group, 0x12) & 127;
        verb(node, 0x3b000 | gain); /* output, left and right, 0 dB */
    }
}

/* Follow a pin through optional mixers/selectors. Commit a route only
 * after finding a stereo DAC, and bound traversal of codec graphs. */
static unsigned route(unsigned node, unsigned group, unsigned depth)
{
    uint32_t caps = param(node, 9);
    unsigned type = (caps >> 20) & 15;
    if (type == 0)
        return (caps & 1) && !(caps & (1 << 9)) ? node : 0;
    if (!depth || (type != 4 && type != 2 && type != 3))
        return 0;
    unsigned length = param(node, 14);
    if (length > 16) /* no long-form or range lists */
        return 0;
    for (unsigned i = 0; i < length; i++) {
        unsigned child = verb(node, 0xf0200 | i) & 255;
        if (!child || child >= 128)
            continue;
        unsigned dac = route(child, group, depth - 1);
        if (!dac)
            continue;
        power(node);
        if (type != 2 && length > 1)
            verb(node, 0x70100 | i);
        if (caps & 2) {
            unsigned gain = param(caps & 8 ? node : group, 13) & 127;
            verb(node, 0x37000 | (i << 8) | gain);
        }
        output_amp(node, group);
        return dac;
    }
    return 0;
}

static bool setup_codec(void)
{
    unsigned groups = param(0, 4);
    for (unsigned i = 0; i < (groups & 255); i++) {
        unsigned group = ((groups >> 16) & 255) + i;
        if ((param(group, 5) & 255) != 1)
            continue;
        verb(group, 0x70500);
        timer_sleep(1);
        unsigned widgets = param(group, 4);
        for (unsigned j = 0; j < (widgets & 255); j++) {
            unsigned pin = ((widgets >> 16) & 255) + j;
            unsigned caps = param(pin, 9);
            if (((caps >> 20) & 15) != 4 || !(param(pin, 12) & 16))
                continue;
            if ((caps & (1 << 9)) || (param(pin, 12) & (1 << 7))) {
                klog("[hda ] skip digital output on pin %u\n", pin);
                continue;
            }
            unsigned config = verb(pin, 0xf1c00);
            if ((config >> 30) == 1 || ((config >> 20) & 15) > 2)
                continue;
            unsigned dac = route(pin, group, 3);
            if (!dac)
                continue;
            power(dac);
            output_amp(dac, group);
            bool headphones = ((config >> 20) & 15) == 2 && (param(pin, 12) & 8);
            verb(pin, headphones ? 0x707c0 : 0x70740);
            if (param(pin, 12) & (1 << 16))
                verb(pin, 0x70c02);
            verb(dac, 0x70600 | (STREAM_ID << 4));
            verb(dac, 0x20000 | STEREO_48K_S16);
            if (timed_out)
                return false;
            klog("[hda ] codec %u pin %u DAC %u, stereo 48000 Hz\n", codec, pin, dac);
            return true;
        }
    }
    return false;
}

static bool prepare(void);

static void run(bool enable)
{
    REG8(stream) = enable ? RUN : 0;
    if (!enable)
        wait_byte(stream, RUN, 0);
}

static unsigned position(void)
{
    return (REG32(stream + 4) / PAGE_SIZE) % PERIODS;
}

static bool hda_init(kernel_device_t *dev, cyclic_output_t *output)
{
    const pci_device_t *pci = dev->bus_data;
    base = pci_mmio(pci, 0, 16384);
    if (!base || memory.virt || !pci_enable_bus_master(pci) || !(REG16(0) & 0xf000))
        return false;
    REG32(0x20) = 0; /* polling */
    REG32(8) = 0;
    if (!wait_byte(8, 1, 0))
        return false;
    timer_sleep(1);
    REG32(8) = 1;
    if (!wait_byte(8, 1, 1))
        return false;
    timer_sleep(3);
    unsigned codecs = REG16(14);
    if (!codecs || !dma_alloc(&memory, (1 + PERIODS) * PAGE_SIZE))
        return false;
    dma_zero(&memory);
    stream = 0x80 + ((REG16(0) >> 8) & 15) * 32;
    corb_entries = ring_size(0x4e);
    rirb_entries = ring_size(0x5e);
    REG32(CORB) = memory.phys;
    REG32(CORB + 4) = REG32(RIRB + 4) = 0;
    REG32(RIRB) = memory.phys + 1024;
    REG16(0x4a) = 0x8000;
    REG16(0x4a) = 0;
    REG16(0x48) = 0;
    REG16(0x58) = 0x8000;
    REG16(0x5a) = 1;
    wp = rp = 0;
    timed_out = false;
    /* Request response status even while INTCTL masks delivery. Some
     * controllers stall the CORB until software acknowledges RINTFL. */
    REG8(0x5c) = 3;
    REG8(0x4c) = 2;
    for (codec = 0; codec < 15; codec++)
        if ((codecs & (1u << codec)) && setup_codec()) {
            *output = (cyclic_output_t){
                .pcm = (void *)(memory.phys + PAGE_SIZE), .rate = 48000,
                .prepare = prepare, .run = run, .position = position
            };
            return true;
        }
    REG8(0x4c) = REG8(0x5c) = 0;
    if (wait_byte(0x4c, 2, 0) && wait_byte(0x5c, 2, 0))
        dma_free(&memory);
    return false;
}

static bool prepare(void)
{
    REG8(stream) = 1;
    if (!wait_byte(stream, 1, 1))
        return false;
    REG8(stream) = 0;
    if (!wait_byte(stream, 1, 0))
        return false;
    uint32_t *bdl = (void *)(memory.phys + BDL);
    for (unsigned i = 0; i < PERIODS; i++) {
        bdl[4 * i] = memory.phys + (i + 1) * PAGE_SIZE;
        bdl[4 * i + 2] = PAGE_SIZE;
        bdl[4 * i + 3] = 1;
    }
    REG8(stream + 2) = STREAM_ID << 4;
    REG8(stream + 3) = 0x1c;
    REG32(stream + 8) = PERIODS * PAGE_SIZE;
    REG16(stream + 12) = PERIODS - 1;
    REG16(stream + 18) = STEREO_48K_S16;
    REG32(stream + 24) = (uintptr_t)bdl;
    REG32(stream + 28) = 0;
    return true;
}

static bool hda_match(const kernel_device_t *dev)
{
    const pci_device_t *pci = dev->bus_data;
    return pci->class_code == 4 && pci->subclass == 3 &&
           (pci->vendor_id == 0x8086 ||
            (pci->vendor_id == 0x1002 && (pci->device_id == 0x4383 || pci->device_id == 0x437b)) ||
            (pci->vendor_id == 0x1022 && pci->device_id == 0x780d) ||
            (pci->vendor_id == 0x15ad && pci->device_id == 0x1977));
}

static bool probe(kernel_device_t *dev)
{
    return audio_attach_cyclic(dev, hda_init);
}

static kernel_driver_t driver = {
    .name = "intel-hda", .bus = DEVICE_BUS_PCI, .match = hda_match, .probe = probe
};
DEVICE_MODULE(driver, INIT_DRIVERS);
