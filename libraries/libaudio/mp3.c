#include <ciel/media.h>
#include <ciel/string.h>
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_ONLY_MP3
#define MINIMP3_NO_SIMD
#include "../../third_party/minimp3/minimp3.h"

/* One stream per loaded provider, like the Vorbis backend. Keep complete
 * frames and bit reservoir state even for tiny reads from the PCM client. */
static struct {
    mp3dec_t decoder;
    uint8_t data[8192];
    int16_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
    unsigned used, offset, frames;
    int eof, active;
} stream;

static int identify(const uint8_t *p, unsigned n)
{
    return n >= 4 && (!memcmp(p, "ID3", 3) ||
           (p[0] == 0xff && (p[1] & 0xe6) == 0xe2 && (p[1] & 0x18) != 8 &&
            (p[2] & 12) != 12 && (p[2] >> 4) != 15));
}

static int refill(ciel_sound_t *s)
{
    while (!stream.eof && stream.used < sizeof(stream.data)) {
        unsigned want = sizeof(stream.data) - stream.used;
        int n = ciel_media_read(&s->input, stream.data + stream.used, want);
        if (n < 0 || (unsigned)n > want)
            return -1;
        stream.used += n;
        stream.eof = !n;
    }
    return 0;
}

static int next_frame(ciel_sound_t *s)
{
    /* Bound resynchronization on corrupt input. */
    for (unsigned attempt = 0; attempt < 16; attempt++) {
        if (stream.used < 4096 && refill(s))
            return -1;
        if (!stream.used || (stream.eof && stream.used == 128 &&
                             !memcmp(stream.data, "TAG", 3))) {
            s->frames_remaining = 0;
            return 0;
        }
        mp3dec_frame_info_t info = {0};
        int n = mp3dec_decode_frame(&stream.decoder, stream.data, stream.used, stream.pcm, &info);
        if (info.frame_bytes <= 0 || (unsigned)info.frame_bytes > stream.used)
            return -1;
        stream.used -= info.frame_bytes;
        memmove(stream.data, stream.data + info.frame_bytes, stream.used);
        if (!n)
            continue;
        if (info.layer != 3 || info.hz < 8000 || info.hz > 48000 ||
            (s->sample_rate && s->sample_rate != (unsigned)info.hz))
            return -1;
        s->channels = info.channels;
        s->sample_rate = info.hz;
        stream.offset = 0;
        stream.frames = n;
        return 1;
    }
    return -1;
}

static int open_mp3(ciel_sound_t *s)
{
    if (stream.active)
        return -1;
    memset(&stream, 0, sizeof(stream));
    mp3dec_init(&stream.decoder);
    const uint8_t *p = s->input.prefix;
    if (!memcmp(p, "ID3", 3)) {
        if (s->input.size < 10 || p[3] < 2 || p[3] > 4 ||
            (p[6] | p[7] | p[8] | p[9]) & 0x80)
            return -1;
        unsigned skip = 10 + ((p[6] << 21) | (p[7] << 14) | (p[8] << 7) | p[9]);
        if (p[3] == 4 && (p[5] & 16))
            skip += 10;
        while (skip) {
            unsigned want = skip < sizeof(stream.data) ? skip : sizeof(stream.data);
            int n = ciel_media_read(&s->input, stream.data, want);
            if (n <= 0 || (unsigned)n > want)
                return -1;
            skip -= n;
        }
    }
    if (next_frame(s) != 1)
        return -1;
    stream.active = 1;
    s->frames_remaining = UINT32_MAX;
    return 0;
}

static int read_mp3(ciel_sound_t *s, int16_t *out, unsigned count)
{
    if (!stream.frames) {
        int result = next_frame(s);
        if (result <= 0)
            return result;
    }
    if (count > stream.frames)
        count = stream.frames;
    for (unsigned i = 0; i < count; i++) {
        unsigned j = stream.offset++ * s->channels;
        out[2*i] = stream.pcm[j];
        out[2*i+1] = stream.pcm[j + s->channels - 1];
    }
    stream.frames -= count;
    return count;
}

static void close_mp3(ciel_sound_t *s)
{
    (void)s;
    stream.active = 0;
}

const ciel_provider_t *ciel_audio_codec_v1(void)
{
    static const ciel_audio_codec_t table = {
        {1, sizeof(table), CIEL_DECODE, identify}, open_mp3, read_mp3, 0, close_mp3
    };
    return &table.base;
}
