/* USB Audio 1.0: one synchronous full-speed stereo sink, no feedback pipe. */
#include "../usb/host.h"
#include <ciel/audio/audio.h>
#include <ciel/audio/output.h>
#include <ciel/lib/string.h>

enum { RATE = 48000, FRAMES = RATE / 1000, WINDOW = 24 };
static usb_device_t *speaker;
static dma_buffer_t queue;
static unsigned gain, rate, phase, head, count, submitted;
static uint8_t used[WINDOW];
static bool failed;

/* Require the AC collection, terminal link, zero-bandwidth alternate and
 * format to describe the same interface. No endpoint frequency controls. */
static bool parse(usb_device_t *d, const uint8_t *p, unsigned n, unsigned *alt)
{
    if (n < 27 || p[0] != 9 || p[1] != 2 || (unsigned)(p[2] | p[3] << 8) != n ||
        p[4] != 2 || !p[5] || p[9] != 9 || p[10] != 4 || p[12] || p[13] ||
        p[14] != 1 || p[15] != 1 || p[16] || p[18] != 9 || p[19] != 0x24 ||
        p[20] != 1 || p[21] || p[22] != 1 || p[25] != 1 || p[26] == p[11])
        return false;
    unsigned stream = p[26], end = 18 + (p[23] | p[24] << 8);
    unsigned terminal = 0, source = 0;
    bool output = false;
    if (end < 27 || end > n)
        return false;
    for (unsigned i = 27; i < end; i += p[i]) {
        if (p[i] < 3 || p[i] > end - i || p[i+1] != 0x24)
            return false;
        const uint8_t *unit = p + i;
        if (unit[0] < 4 || !unit[3] || output)
            return false;
        if (unit[2] == 2) {
            if (unit[0] != 12 || terminal || unit[4] != 1 || unit[5] != 1 || unit[7] != 2)
                return false;
            terminal = source = unit[3];
        } else if (unit[2] == 6) {
            if (unit[0] < 10 || !terminal || source != terminal || unit[4] != source ||
                unit[3] == source || unit[0] != 7 + 3 * unit[5])
                return false;
            source = unit[3];
        } else if (unit[2] == 3) {
            if (unit[0] != 9 || !source || unit[7] != source || unit[5] != 3 ||
                unit[3] == terminal || unit[3] == source)
                return false;
            output = true;
        } else {
            return false;
        }
    }
    p += end;
    n -= end;
    if (!output || n != 52 || p[0] != 9 || p[1] != 4 || p[2] != stream ||
        p[3] || p[4] || p[5] != 1 || p[6] != 2 || p[7])
        return false;
    p += 9;
    if (p[0] != 9 || p[1] != 4 || p[2] != stream || !p[3] || p[4] != 1 ||
        p[5] != 1 || p[6] != 2 || p[7])
        return false;
    static const uint8_t format[] = {11, 0x24, 2, 1, 2, 2, 16, 1, 0x80, 0xbb, 0};
    if (p[9] != 7 || p[10] != 0x24 || p[11] != 1 || p[12] != terminal ||
        p[14] != 1 || p[15] || memcmp(p + 16, format, sizeof(format)))
        return false;
    const uint8_t *ep = p + 27;
    if (ep[0] != 9 || ep[1] != 5 || !ep[2] || ep[2] > 15 || ep[3] != 0x0d ||
        ep[4] != FRAMES * 4 || ep[5] || ep[6] != 1 || ep[7] || ep[8] ||
        ep[9] != 7 || ep[10] != 0x25 || ep[11] != 1 || ep[12])
        return false;
    *alt = p[3];
    d->interface = stream;
    d->out = (usb_endpoint_t){ep[2], 0, 1, FRAMES * 4};
    return true;
}

static void stop(void)
{
    speaker->ops->iso->cancel(speaker);
    phase = head = count = submitted = 0;
}

static void start(unsigned hz) { rate = hz; }
static void pause_stream(bool paused) { if (paused) stop(); }
static void volume(unsigned percent, bool muted) { gain = muted ? 0 : percent; }

static unsigned poll(uint64_t played, unsigned pending, bool draining)
{
    const usb_iso_t *iso = speaker->ops->iso;
    int done = iso->reap(speaker);
    if (done < 0 || (unsigned)done > count) {
        failed = true;
        return 0;
    }
    unsigned retired = 0;
    while (done--) {
        retired += used[head];
        head = (head + 1) % WINDOW;
        count--;
    }
    submitted -= retired;
    unsigned left = pending - retired - submitted;
    const int16_t *input = queue.virt;
    while (left && count < WINDOW) {
        if (!draining && left * RATE < phase + FRAMES * rate)
            break;
        int16_t packet[2 * FRAMES] = {0};
        unsigned take = 0, fraction = phase;
        for (unsigned i = 0; i < FRAMES && take < left; i++) {
            unsigned j = (played + retired + submitted + take) % QUEUE_FRAMES;
            packet[2 * i] = (int)input[2 * j] * (int)gain / 100;
            packet[2 * i + 1] = (int)input[2 * j + 1] * (int)gain / 100;
            fraction += rate;
            if (fraction >= RATE) {
                fraction -= RATE;
                take++;
            }
        }
        int result = iso->submit(speaker, packet);
        if (result <= 0) {
            failed = result < 0;
            break;
        }
        phase = fraction;
        used[(head + count++) % WINDOW] = take;
        submitted += take;
        left -= take;
    }
    return retired;
}

static const queued_output_t output = {start, stop, pause_stream, volume, poll};

static void disconnect(void)
{
    usb_device_t *d = speaker;
    audio_detach_queue(&output);
    d->ops->iso->close(d);
    if (d->ops->connected(d)) {
        d->ops->control(d, (usb_setup_t){1, 11, 0, d->interface, 0}, NULL);
        d->ops->control(d, (usb_setup_t){0, 9, 0, 0, 0}, NULL);
    }
    dma_free(&queue);
    speaker = NULL;
}

static bool probe(usb_device_t *d)
{
    uint8_t data[512];
    unsigned alt;
    usb_setup_t get = {0x80, 6, 0x200, 0, 9};
    if (speaker || audio_available() || !d->ops->iso || d->speed != 1 ||
        !d->ops->control(d, get, data))
        return false;
    get.length = data[2] | data[3] << 8;
    if (get.length < 9 || get.length > sizeof(data) || !d->ops->control(d, get, data) ||
        !parse(d, data, get.length, &alt) || !dma_alloc(&queue, QUEUE_FRAMES * 4))
        return false;
    if (!d->ops->iso->open(d)) {
        dma_free(&queue);
        return false;
    }
    speaker = d;
    failed = false;
    volume(audio_get_volume(), audio_is_muted());
    if (!d->ops->control(d, (usb_setup_t){0, 9, data[5], 0, 0}, NULL) ||
        !d->ops->control(d, (usb_setup_t){1, 11, alt, d->interface, 0}, NULL) ||
        !audio_attach_queue(&output, &queue)) {
        disconnect();
        return false;
    }
    klog("[uac1] interface %u alt %u: 48000 Hz stereo on %s\n", d->interface, alt, d->ops->name);
    return true;
}

static bool healthy(void) { return !failed; }

static bool init(void)
{
    static const usb_audio_t driver = {probe, healthy, disconnect};
    return usb_audio_bind(&driver);
}

static void cleanup(void) {}
const module_entry_t ciel_module = {MODULE_ABI, MODULE_BUILD, init, cleanup};
