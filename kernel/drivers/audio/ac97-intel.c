/* Intel ICH native audio: PCM out buffer descriptor list and AC-link. */
#include <ciel/audio/output.h>
#include <arch/io.h>
#include <arch/platform.h>
#include <ciel/audio/audio.h>

#define AC97_CLASS       0x04
#define AC97_SUBCLASS    0x01
#define AC97_VENDOR_ID  0x8086
#define AC97_BUFFER_COUNT 32u
#define AC97_BUFFER_FRAMES (QUEUE_FRAMES / AC97_BUFFER_COUNT)

#define AC97_MIXER_RESET 0x00
#define AC97_MASTER_VOL  0x02
#define AC97_PCM_VOL     0x18
#define AC97_EXT_CTRL    0x2a
#define AC97_PCM_RATE    0x2c

#define AC97_PO_BDBAR    0x10
#define AC97_PO_CIV      0x14
#define AC97_PO_LVI      0x15
#define AC97_PO_SR       0x16
#define AC97_PO_PICB     0x18
#define AC97_PO_CR       0x1b
#define AC97_GLOB_CNT    0x2c

#define AC97_SR_DCH      0x01
#define AC97_SR_LVBCI    0x04
#define AC97_SR_BCIS     0x08
#define AC97_SR_FIFOE    0x10
#define AC97_CR_RUN      0x01
#define AC97_CR_RESET    0x02

typedef struct {
    uint32_t address;
    uint16_t length;
    uint16_t flags;
} ac97_bdle_t;

static uint16_t     mixer_base;
static uint16_t     bus_master_base;
static dma_buffer_t descriptors;
static dma_buffer_t samples;
static uint32_t queued_frames;
static uint64_t played_frames;
static uint32_t submitted_frames;
static uint32_t descriptor_frames[AC97_BUFFER_COUNT];
static uint8_t current_descriptor;
static uint8_t last_valid_descriptor;
static uint8_t in_flight;
static bool stream_draining;
static bool dma_running;

static uint16_t ac97_mixer_read(uint8_t offset)
{
    return inw((uint16_t)(mixer_base + offset));
}

static void ac97_mixer_write(uint8_t offset, uint16_t value)
{
    outw((uint16_t)(mixer_base + offset), value);
}

static bool ac97_match(const kernel_device_t *device)
{
    if (!device || device->bus != DEVICE_BUS_PCI)
        return false;
    const pci_device_t *pci = device->bus_data;
    if (!pci || pci->class_code != AC97_CLASS || pci->subclass != AC97_SUBCLASS ||
        pci->vendor_id != AC97_VENDOR_ID)
        return false;
    switch (pci->device_id) {
    case 0x2415: case 0x2425: case 0x2445: case 0x2485:
    case 0x24c5: case 0x24d5: case 0x266e:
        return true;
    default:
        return false;
    }
}

static void ac97_prepare_descriptor(uint8_t descriptor, uint32_t offset,
                                    uint32_t frames)
{
    ac97_bdle_t *bdle = (ac97_bdle_t *)descriptors.virt;
    bdle[descriptor].address = (uint32_t)(samples.phys + offset * 4u);
    bdle[descriptor].length = (uint16_t)(frames * 2u);
    bdle[descriptor].flags = 0x8000;
    descriptor_frames[descriptor] = frames;
}

static void ac97_reset_dma(void)
{
    outb((uint16_t)(bus_master_base + AC97_PO_CR), 0);
    for (uint32_t i = 0; i < 100000; i++) {
        if (inw((uint16_t)(bus_master_base + AC97_PO_SR)) & AC97_SR_DCH)
            break;
        io_wait();
    }
    outb((uint16_t)(bus_master_base + AC97_PO_CR), AC97_CR_RESET);
    for (uint32_t i = 0; i < 100000; i++) {
        if (!(inb((uint16_t)(bus_master_base + AC97_PO_CR)) & AC97_CR_RESET))
            break;
        io_wait();
    }
}

static uint32_t ac97_next_submission(void)
{
    uint32_t available_frames = queued_frames - submitted_frames;
    if (available_frames >= AC97_BUFFER_FRAMES)
        return AC97_BUFFER_FRAMES;
    return stream_draining ? available_frames : 0;
}

static void ac97_start_dma(void)
{
    uint32_t frames = ac97_next_submission();
    if (!frames)
        return;

    current_descriptor = 0;
    last_valid_descriptor = 0;
    in_flight = 0;
    while (frames && in_flight < AC97_BUFFER_COUNT) {
        uint32_t offset = (uint32_t)((played_frames + submitted_frames) %
                          (AC97_BUFFER_FRAMES * AC97_BUFFER_COUNT));
        ac97_prepare_descriptor(last_valid_descriptor, offset, frames);
        submitted_frames += frames;
        in_flight++;
        frames = ac97_next_submission();
        if (frames && in_flight < AC97_BUFFER_COUNT)
            last_valid_descriptor = (uint8_t)(last_valid_descriptor + 1);
    }

    outl((uint16_t)(bus_master_base + AC97_PO_BDBAR),
         (uint32_t)descriptors.phys);
    outw((uint16_t)(bus_master_base + AC97_PO_SR),
         AC97_SR_LVBCI | AC97_SR_BCIS | AC97_SR_FIFOE);
    outb((uint16_t)(bus_master_base + AC97_PO_LVI), last_valid_descriptor);
    outb((uint16_t)(bus_master_base + AC97_PO_CR), AC97_CR_RUN);
    dma_running = true;
}

static void ac97_complete_descriptor(uint8_t descriptor)
{
    uint32_t frames = descriptor_frames[descriptor];
    if (frames > queued_frames || frames > submitted_frames)
        frames = MIN(queued_frames, submitted_frames);
    played_frames += frames;
    queued_frames -= frames;
    submitted_frames -= frames;
    descriptor_frames[descriptor] = 0;
    if (in_flight)
        in_flight--;
}

static void ac97_extend_dma(void)
{
    uint32_t frames = ac97_next_submission();
    while (frames && in_flight < AC97_BUFFER_COUNT) {
        uint8_t descriptor = (uint8_t)((last_valid_descriptor + 1) %
                                       AC97_BUFFER_COUNT);
        uint32_t offset = (uint32_t)((played_frames + submitted_frames) %
                          (AC97_BUFFER_FRAMES * AC97_BUFFER_COUNT));
        ac97_prepare_descriptor(descriptor, offset, frames);
        submitted_frames += frames;
        in_flight++;
        last_valid_descriptor = descriptor;
        outb((uint16_t)(bus_master_base + AC97_PO_LVI), descriptor);
        frames = ac97_next_submission();
    }
}

static void update(void)
{
    if (!dma_running) {
        ac97_start_dma();
        return;
    }

    uint16_t status = inw((uint16_t)(bus_master_base + AC97_PO_SR));
    uint8_t civ = inb((uint16_t)(bus_master_base + AC97_PO_CIV));
    while (current_descriptor != civ && in_flight) {
        ac97_complete_descriptor(current_descriptor);
        current_descriptor = (uint8_t)((current_descriptor + 1) %
                                       AC97_BUFFER_COUNT);
    }

    uint16_t remaining = inw((uint16_t)(bus_master_base + AC97_PO_PICB));
    if ((status & AC97_SR_DCH) && (status & AC97_SR_LVBCI) &&
        remaining == 0 && in_flight) {
        while (in_flight) {
            ac97_complete_descriptor(current_descriptor);
            current_descriptor = (uint8_t)((current_descriptor + 1) %
                                           AC97_BUFFER_COUNT);
        }
        dma_running = false;
        ac97_reset_dma();
    }

    if (status & (AC97_SR_LVBCI | AC97_SR_BCIS | AC97_SR_FIFOE))
        outw((uint16_t)(bus_master_base + AC97_PO_SR),
             status & (AC97_SR_LVBCI | AC97_SR_BCIS | AC97_SR_FIFOE));

    if (dma_running)
        ac97_extend_dma();
    else
        ac97_start_dma();
}

static void start(unsigned rate)
{
    ac97_mixer_write(AC97_PCM_RATE, rate);
}

static void stop(void)
{
    ac97_reset_dma();
    dma_running = false;
    in_flight = submitted_frames = 0;
}

static void pause(bool paused)
{
    if (dma_running)
        outb(bus_master_base + AC97_PO_CR, paused ? 0 : AC97_CR_RUN);
}

static void volume(unsigned value, bool muted)
{
    unsigned attenuation = (100 - value) * 31 / 100;
    ac97_mixer_write(AC97_MASTER_VOL, attenuation | (attenuation << 8) | (muted ? 0x8000 : 0));
}

static unsigned poll(uint64_t played, unsigned pending, bool draining)
{
    played_frames = played;
    queued_frames = pending;
    stream_draining = draining;
    update();
    return pending - queued_frames;
}

static bool probe(kernel_device_t *dev)
{
    static const queued_output_t ops = {start, stop, pause, volume, poll};
    const pci_device_t *p = dev->bus_data;
    if (audio_available())
        return false;
    mixer_base = pci_io_bar(p, 0, 256);
    bus_master_base = pci_io_bar(p, 1, 64);
    if (!mixer_base || !bus_master_base || !pci_enable_bus_master(p))
        return false;
    outl(bus_master_base + AC97_GLOB_CNT, 0);
    timer_sleep(2);
    outl(bus_master_base + AC97_GLOB_CNT, 2);
    for (unsigned i = 0; i < 500 && !(inl(bus_master_base + 0x30) & 0x100); i++)
        timer_sleep(1);
    if (!(inl(bus_master_base + 0x30) & 0x100))
        return false;
    ac97_mixer_write(AC97_MIXER_RESET, 0);
    for (unsigned i = 0; i < 100 && !(ac97_mixer_read(0x26) & 2); i++)
        timer_sleep(1);
    uint16_t ext = ac97_mixer_read(AC97_EXT_CTRL);
    if (!(ac97_mixer_read(0x26) & 2) || ext == 0xffff)
        return false;
    ac97_mixer_write(AC97_EXT_CTRL, ext | 1);
    if (!(ac97_mixer_read(AC97_EXT_CTRL) & 1))
        return false;
    if (!dma_alloc(&descriptors, sizeof(ac97_bdle_t) * AC97_BUFFER_COUNT) ||
        !dma_alloc(&samples, QUEUE_FRAMES * 4))
        goto fail;
    dma_zero(&descriptors);
    dma_zero(&samples);
    if (!audio_attach_queue(&ops, &samples))
        goto fail;
    ac97_mixer_write(AC97_MASTER_VOL, 0);
    ac97_mixer_write(AC97_PCM_VOL, 0);
    klog("[audio] Intel AC'97 PCM output at I/O 0x%04x/0x%04x\n",
         mixer_base, bus_master_base);
    return true;
fail:
    dma_free(&descriptors);
    dma_free(&samples);
    return false;
}

static kernel_driver_t driver = {
    .name = "ac97-audio", .bus = DEVICE_BUS_PCI, .match = ac97_match, .probe = probe
};
DEVICE_MODULE(driver, INIT_DRIVERS);
