#include <ciel/api.h>
#include <ciel/heap.h>
#include <ciel/media.h>
#include <ciel/string.h>
#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_STDIO
#define DR_FLAC_NO_OGG
#define DR_FLAC_NO_SIMD
#define DRFLAC_API static
#define DRFLAC_PRIVATE static
#define DRFLAC_ASSERT(x) ((void)0)
#define DRFLAC_MALLOC(n) kmalloc(n)
#define DRFLAC_REALLOC(p,n) krealloc(p,n)
#define DRFLAC_FREE(p) kfree(p)
#include "../../third_party/dr_libs/dr_flac.h"

static drflac *active;
static int failed;
static int descriptor;
static uint64_t position;

static int identify(const uint8_t *p, unsigned n)
{
    return n >= 4 && !memcmp(p, "fLaC", 4);
}

static size_t read_bytes(void *context, void *out, size_t bytes)
{
    size_t done = 0;
    while (done < bytes) {
        int n = ciel_media_read(context, (uint8_t *)out + done, bytes - done);
        if (n < 0 || (unsigned)n > bytes - done)
            failed = 1;
        if (!n || failed)
            break;
        done += n;
    }
    position += done;
    return done;
}

static drflac_bool32 skip_bytes(void *context, int offset, drflac_seek_origin origin)
{
    if (descriptor >= 0) {
        uint64_t at = origin == DRFLAC_SEEK_CUR ? position : 0;
        if (origin == DRFLAC_SEEK_END || (offset < 0 && at < 0u - (unsigned)offset) ||
            ciel_seek(descriptor, at + offset) < 0)
            return 0;
        ciel_input_t *input = context;
        input->pos = input->size;
        position = at + offset;
        return 1;
    }
    /* A streaming opener can only skip metadata forwards. */
    if (origin != DRFLAC_SEEK_CUR || offset < 0)
        return 0;
    uint8_t buffer[1024];
    while (offset) {
        unsigned n = (unsigned)offset < sizeof(buffer) ? (unsigned)offset : sizeof(buffer);
        if (read_bytes(context, buffer, n) != n)
            return 0;
        offset -= n;
    }
    return 1;
}

static void close_flac(ciel_sound_t *s)
{
    (void)s;
    if (active)
        drflac_close(active);
    active = NULL;
    scratch_reset();
}

static int open_flac(ciel_sound_t *s)
{
    if (active)
        return -1;
    failed = 0;
    descriptor = -1;
    position = 0;
    active = drflac_open(read_bytes, skip_bytes, NULL, &s->input, NULL);
    if (!active || failed || active->channels > 2 || active->sampleRate < 8000 ||
        active->sampleRate > 48000) {
        close_flac(s);
        return -1;
    }
    s->sample_rate = active->sampleRate;
    s->channels = active->channels;
    s->frames_remaining = active->totalPCMFrameCount && active->totalPCMFrameCount < UINT32_MAX ?
                          (unsigned)active->totalPCMFrameCount : UINT32_MAX;
    return 0;
}

static int read_flac(ciel_sound_t *s, int16_t *out, unsigned count)
{
    if (count > s->frames_remaining)
        count = s->frames_remaining;
    unsigned n = (unsigned)drflac_read_pcm_frames_s16(active, count, out);
    if (failed || (!n && count && s->frames_remaining != UINT32_MAX))
        return -1;
    if (s->channels == 1)
        for (unsigned i = n; i; i--)
            out[2*i-1] = out[2*i-2] = out[i-1];
    if (!n)
        s->frames_remaining = 0;
    else if (s->frames_remaining != UINT32_MAX)
        s->frames_remaining -= n;
    return n;
}

static int seek_flac(ciel_sound_t *s, int fd, unsigned frame)
{
    descriptor = fd;
    failed = 0;
    if (frame != s->total && (!drflac_seek_to_pcm_frame(active, frame) || failed))
        return -1;
    s->frames_remaining = s->total - frame;
    return 0;
}

const ciel_provider_t *ciel_audio_codec_v1(void)
{
    static const ciel_audio_codec_t table = {
        {1, sizeof(table), CIEL_DECODE, identify}, open_flac, read_flac, seek_flac, close_flac
    };
    return &table.base;
}
