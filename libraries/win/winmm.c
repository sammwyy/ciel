#include <ciel/api.h>
#include <time.h>
#include "bridge.h"

typedef struct {
    uint16_t tag, channels;
    unsigned rate, bytes_per_second;
    uint16_t stride, bits;
} format_t;
typedef struct {
    char *data;
    unsigned length, recorded, user, flags, loops, next, reserved;
} header_t;

static int device = -1;
static unsigned stride;
static unsigned WINAPI timeGetTime(void)
{
    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec*1000u + ts.tv_nsec/1000000;
}

static unsigned WINAPI waveOutOpen(unsigned *out, unsigned id, const format_t *f,
                                   unsigned callback, unsigned user, unsigned flags)
{
    (void)user;
    if (id && id != ~0u) return 2;
    if (callback || (flags & ~1u)) return 8;
    if (!f || f->tag != 1 || (f->channels != 1 && f->channels != 2) ||
        (f->bits != 8 && f->bits != 16) || f->stride != f->channels*f->bits/8 ||
        f->rate < 8000 || f->rate > 48000) return 32;
    if (flags & 1) return 0;
    if (!out || device >= 0) return 4;
    device = ciel_pcm_open(&(ciel_pcm_format_t){f->rate, f->channels, f->bits});
    if (device < 0) return 6;
    stride = f->stride;
    *out = device+1;
    return 0;
}
static int valid(unsigned handle) { return device >= 0 && handle == (unsigned)device+1; }

static unsigned WINAPI waveOutPrepareHeader(unsigned handle, header_t *h, unsigned size)
{
    if (!valid(handle)) return 5;
    if (!h || !h->data || size < sizeof(*h) || h->length % stride) return 11;
    h->flags |= 2;
    return 0;
}
static unsigned WINAPI waveOutUnprepareHeader(unsigned handle, header_t *h, unsigned size)
{
    if (!valid(handle)) return 5;
    if (!h || size < sizeof(*h)) return 11;
    h->flags &= ~2u;
    return 0;
}
static unsigned WINAPI waveOutWrite(unsigned handle, header_t *h, unsigned size)
{
    if (!valid(handle)) return 5;
    if (!h || size < sizeof(*h) || !h->data || h->length % stride) return 11;
    if (!(h->flags & 2)) return 34;
    if (h->flags & 12) return 8;
    h->flags &= ~1u;
    for (unsigned at = 0; at < h->length;) {
        unsigned frames = (h->length-at)/stride;
        int n = ciel_pcm_write(device, h->data+at, frames > 256 ? 256 : frames);
        if (n < 0 || (!n && ciel_pcm_wait(device, 4096) < 0)) return 1;
        at += n*stride;
    }
    if (ciel_audio_control(device, CIEL_AUDIO_DRAIN) < 0 || ciel_pcm_wait(device, 0) < 0)
        return 1;
    h->flags |= 1;
    return 0;
}
static unsigned WINAPI waveOutClose(unsigned handle)
{
    if (!valid(handle) || ciel_audio_control(device, CIEL_AUDIO_CLOSE) < 0) return 5;
    device = -1;
    return 0;
}

void *ciel_win_resolve(const char *symbol, uint16_t ordinal)
{
    (void)ordinal;
    if (!symbol) return NULL;
    EXPORT(timeGetTime); EXPORT(waveOutOpen); EXPORT(waveOutPrepareHeader);
    EXPORT(waveOutWrite); EXPORT(waveOutUnprepareHeader); EXPORT(waveOutClose);
    return NULL;
}
