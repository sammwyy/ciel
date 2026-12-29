#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../kernel/drivers/audio/usb-audio.c"

static uint8_t config[] = {
    9, 2, 0, 0, 2, 1, 0, 0x80, 50,
    9, 4, 0, 0, 0, 1, 1, 0, 0,
    9, 0x24, 1, 0, 1, 30, 0, 1, 2,
    12, 0x24, 2, 1, 1, 1, 0, 2, 3, 0, 0, 0,
    9, 0x24, 3, 2, 1, 3, 0, 1, 0,
    9, 4, 2, 0, 0, 1, 2, 0, 0,
    9, 4, 2, 3, 1, 1, 2, 0, 0,
    7, 0x24, 1, 1, 0, 1, 0,
    11, 0x24, 2, 1, 2, 2, 16, 1, 0x80, 0xbb, 0,
    9, 5, 7, 0x0d, 192, 0, 1, 0, 0,
    7, 0x25, 1, 0, 0, 0, 0
};
static const queued_output_t *active;
static unsigned alternate, configuration, allocated, packets;
static bool reject, reserved, error;
static int completed;

void klog(const char *fmt, ...) {}
bool audio_available(void) { return active != NULL; }
uint8_t audio_get_volume(void) { return 50; }
bool audio_is_muted(void) { return false; }
bool usb_audio_bind(const usb_audio_t *driver) { return true; }
bool dma_alloc(dma_buffer_t *b, size_t size)
{
    b->virt = calloc(1, size);
    allocated++;
    return true;
}
void dma_free(dma_buffer_t *b) { free(b->virt); allocated--; }
bool audio_attach_queue(const queued_output_t *ops, const dma_buffer_t *b)
{
    assert(!active && reserved && configuration == 1 && alternate == 3);
    active = ops;
    return true;
}
void audio_detach_queue(const queued_output_t *ops)
{
    if (active) {
        assert(active == ops);
        active->stop();
        active = NULL;
    }
}
static bool connected(usb_device_t *d) { return true; }
static bool control(usb_device_t *d, usb_setup_t s, void *buf)
{
    if (s.request == 6) {
        assert(s.type == 0x80 && s.value == 0x200 && s.length <= sizeof(config));
        memcpy(buf, config, s.length);
    } else if (s.request == 9) {
        assert(!s.type && !s.index);
        configuration = s.value;
    } else {
        assert(s.type == 1 && s.request == 11 && s.index == 2);
        if (reject && s.value)
            return false;
        alternate = s.value;
    }
    return true;
}
static bool reserve(usb_device_t *d)
{
    assert(d->out.number == 7 && d->out.packet == 192 && !reserved);
    return reserved = true;
}
static void release(usb_device_t *d) { reserved = false; }
static void cancel(usb_device_t *d) { completed = 0; }
static int reap(usb_device_t *d)
{
    int result = error ? -1 : completed;
    completed = 0;
    return result;
}
static int send_packet(usb_device_t *d, const void *buf)
{
    const int16_t *s = buf;
    if (!packets)
        assert(s[0] == 100 && s[1] == -50 && s[6] == 7);
    packets++;
    return 1;
}

int main(void)
{
    const usb_iso_t iso = {reserve, release, cancel, send_packet, reap};
    const usb_ops_t ops = {.iso = &iso, .control = control, .connected = connected};
    usb_device_t d = {.ops = &ops, .speed = 1};
    unsigned alt;
    for (unsigned n = 0; n < sizeof(config); n++) {
        config[2] = n;
        assert(!parse(&d, config, n, &alt));
    }
    config[2] = sizeof(config);
    for (unsigned i = 0; i < 4; i++) {
        unsigned offset = (unsigned[]){26, 69, 74, 87}[i];
        config[offset] ^= 8;
        assert(!probe(&d) && !allocated);
        config[offset] ^= 8;
    }
    reject = true;
    assert(!probe(&d) && !active && !allocated && !reserved && !configuration);
    reject = false;
    assert(probe(&d));
    active->stop();
    active->start(22050);
    int16_t *pcm = queue.virt;
    pcm[2 * QUEUE_FRAMES - 2] = 200;
    pcm[2 * QUEUE_FRAMES - 1] = -100;
    pcm[0] = 14;
    assert(!active->poll(QUEUE_FRAMES - 1, 441, true) && packets == 20);
    completed = 19;
    assert(active->poll(QUEUE_FRAMES - 1, 441, true) == 418);
    completed = 1;
    assert(active->poll(417, 23, true) == 23);
    active->pause(true);
    active->pause(false);
    assert(!active->poll(440, 1, true) && packets == 21);
    error = true;
    assert(!active->poll(440, 1, true) && !healthy());
    disconnect();
    assert(!active && !allocated && !reserved && !configuration && !alternate);
    puts("UAC1: descriptor gates, alternate rollback, fractional rate, wrap, drain and error: OK");
}
