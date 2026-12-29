/* Creative DSP 4.x, auto-initialized stereo playback. Only the declared
 * 220h/IRQ5/DMA1+5 resource profile has a matching 8237 port map. */
#include <arch/io.h>
#include <arch/platform.h>
#include <ciel/audio/output.h>
#include <ciel/device/isa.h>
#include <ciel/lib/string.h>
#include <ciel/mm/heap.h>

enum { RATE = 44100, SAMPLES = 2 * PERIOD, BLOCK = SAMPLES - 1 };
static const isa_resources_t *card;
static uint8_t *buffer;
static int16_t *pcm;
static volatile unsigned current;
static bool started;

static bool write_dsp(uint8_t value)
{
    for (unsigned i = 0; i < 10000; i++)
        if (!(inb(card->port + 12) & 128)) {
            outb(card->port + 12, value);
            return true;
        }
    return false;
}

static int read_dsp(void)
{
    for (unsigned i = 0; i < 10000; i++)
        if (inb(card->port + 14) & 128)
            return inb(card->port + 10);
    return -1;
}

static bool reset(void)
{
    outb(card->port + 6, 1);
    for (unsigned i = 0; i < 16; i++)
        io_wait();
    outb(card->port + 6, 0);
    return read_dsp() == 0xaa;
}

static void acknowledge(regs_t *regs)
{
    outb(card->port + 4, 0x82);
    if (inb(card->port + 5) & (card->use16 ? 2 : 1)) {
        inb(card->port + (card->use16 ? 15 : 14));
        current = (current + 1) % PERIODS;
    }
}

static unsigned position(void) { return current; }

static void commit(unsigned period)
{
    unsigned first = SAMPLES * period;
    for (unsigned i = first; i < first + SAMPLES; i++)
        buffer[i] = (pcm[i] >> 8) + 128;
}

static bool prepare(void)
{
    bool wide = card->use16;
    unsigned addr = (uintptr_t)buffer >> wide;
    unsigned count = SAMPLES * PERIODS - 1;
    unsigned address_port = wide ? 0xc4 : 2, count_port = wide ? 0xc6 : 3;
    started = false;
    current = 0;
    outb(wide ? 0xd4 : 0x0a, 5);
    if (!reset())
        return false;
    if (!wide)
        memset(buffer, 128, SAMPLES * PERIODS);
    outb(wide ? 0xd8 : 0x0c, 0);
    outb(wide ? 0xd6 : 0x0b, 0x59);
    outb(address_port, addr);
    outb(address_port, addr >> 8);
    outb(wide ? 0x8b : 0x83, (uintptr_t)buffer >> 16);
    outb(count_port, count);
    outb(count_port, count >> 8);
    return write_dsp(0xd1) && write_dsp(0x41) &&
           write_dsp(RATE >> 8) && write_dsp(RATE & 255);
}

static void run(bool enable)
{
    bool wide = card->use16;
    if (!enable) {
        if (started)
            write_dsp(wide ? 0xd5 : 0xd0);
        outb(wide ? 0xd4 : 0x0a, 5);
        return;
    }
    if (!started) {
        started = write_dsp(wide ? 0xb6 : 0xc6) && write_dsp(wide ? 0x30 : 0x20) &&
                  write_dsp(BLOCK & 255) && write_dsp(BLOCK >> 8);
        if (!started)
            return;
    } else if (!write_dsp(wide ? 0xd6 : 0xd4))
        return;
    outb(wide ? 0xd4 : 0x0a, 1);
}

static bool init(kernel_device_t *dev, cyclic_output_t *output)
{
    card = dev->bus_data;
    if (card->port != 0x220 || card->irq != 5 || card->dma8 != 1 || card->dma16 != 5 ||
        !reset() || !write_dsp(0xe1) || read_dsp() != 4)
        return false;
    int revision = read_dsp();
    if (revision < 0)
        return false;
    unsigned frames = card->use16 ? PERIODS : PERIODS / 2;
    buffer = pmm_alloc_isa(frames);
    if (!buffer)
        return false;
    pcm = card->use16 ? (void *)buffer : kmalloc(PERIODS * PAGE_SIZE);
    if (!pcm) {
        pmm_free_contig(buffer, frames);
        return false;
    }
    *output = (cyclic_output_t){
        .pcm = pcm, .rate = RATE, .prepare = prepare, .run = run, .position = position,
        .commit = card->use16 ? NULL : commit
    };
    irq_install(card->irq, acknowledge);
    klog("[sb16] DSP 4.%02u, %u-bit DMA at %08x\n", revision, card->use16 ? 16 : 8,
         (unsigned)(uintptr_t)buffer);
    return true;
}

static bool match(const kernel_device_t *dev)
{
    return !strcmp(dev->name, "isa:sb16");
}

static bool probe(kernel_device_t *dev)
{
    return audio_attach_cyclic(dev, init);
}

static kernel_driver_t driver = {
    .name = "sb16", .bus = DEVICE_BUS_ISA, .match = match, .probe = probe
};
DEVICE_MODULE(driver, INIT_DRIVERS);
