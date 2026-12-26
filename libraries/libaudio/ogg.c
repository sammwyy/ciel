#include <ciel/media.h>
#include <ciel/string.h>
#define STB_VORBIS_NO_PULLDATA_API
#include "../../third_party/stb_vorbis/stb_vorbis.c"

static char arena[384 * 1024] __attribute__((aligned(16)));
static uint8_t input[65536];
static unsigned buffered;
static float **pcm;
static int left, position;
static stb_vorbis *active;

/* Always supply stb's explicit arena. Never fall back to a host heap. */
void *kmalloc(size_t size) { (void)size; return 0; }
void kfree(void *ptr) { (void)ptr; }

static int identify(const uint8_t *p, unsigned n)
{
    return n >= 35 && !memcmp(p, "OggS", 4) && !memcmp(p + 28, "\1vorbis", 7);
}

static int more(ciel_sound_t *s)
{
    if (buffered == sizeof(input))
        return -1;
    unsigned want = sizeof(input) - buffered;
    int n = ciel_media_read(&s->input, input + buffered, want);
    if (n < 0 || (unsigned)n > want)
        return -1;
    buffered += n;
    return n;
}

static int consume(unsigned count)
{
    if (count > buffered)
        return -1;
    buffered -= count;
    memmove(input, input + count, buffered);
    return 0;
}

static int open_ogg(ciel_sound_t *s)
{
    if (active)
        return -1;
    buffered = left = 0;
    stb_vorbis_alloc alloc = {arena, sizeof(arena)};
    while (more(s) > 0) {
        int used, error;
        active = stb_vorbis_open_pushdata(input, buffered, &used, &error, &alloc);
        if (!active) {
            if (error == VORBIS_need_more_data)
                continue;
            return -1;
        }
        stb_vorbis_info info = stb_vorbis_get_info(active);
        if (consume(used) || info.channels < 1 || info.channels > 2 ||
            info.sample_rate < 8000 || info.sample_rate > 48000) {
            stb_vorbis_close(active);
            active = 0;
            return -1;
        }
        s->sample_rate = info.sample_rate;
        s->channels = info.channels;
        s->frames_remaining = UINT32_MAX;
        return 0;
    }
    return -1;
}

static int16_t sample(float x)
{
    return x >= 1 ? 32767 : x <= -1 ? -32767 : (int16_t)(x * 32767);
}

static int read_ogg(ciel_sound_t *s, int16_t *out, unsigned frames)
{
    while (!left) {
        int channels;
        int n = stb_vorbis_decode_frame_pushdata(active, input, buffered,
                                                  &channels, &pcm, &left);
        if (consume(n) || left < 0 || (left && channels != (int)s->channels))
            return -1;
        position = 0;
        if (!n && !left) {
            int r = more(s);
            if (r < 0)
                return -1;
            if (!r) {
                s->frames_remaining = 0;
                return buffered ? -1 : 0;
            }
        }
    }
    if (frames > (unsigned)left)
        frames = left;
    for (unsigned i = 0; i < frames; i++, position++) {
        out[2*i] = sample(pcm[0][position]);
        out[2*i+1] = sample(pcm[s->channels - 1][position]);
    }
    left -= frames;
    return frames;
}

static void close_ogg(ciel_sound_t *s)
{
    (void)s;
    stb_vorbis_close(active);
    active = 0;
}

const ciel_provider_t *ciel_audio_codec_v1(void)
{
    static const ciel_audio_codec_t table = {
        {1, sizeof(table), CIEL_DECODE, identify}, open_ogg, read_ogg, 0, close_ogg
    };
    return &table.base;
}
