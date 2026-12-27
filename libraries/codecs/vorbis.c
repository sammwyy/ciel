#include <ciel/api.h>
#include <ciel/string.h>
#include "provider.h"

static int file_read_bytes(uint8_t *dst, unsigned count);
static unsigned file_offset(void);
static int file_jump(unsigned at);
#define CIEL_VORBIS_FILE
#define STB_VORBIS_NO_INTEGER_CONVERSION
#include "../../third_party/stb_vorbis/stb_vorbis.c"

static char arena[384 * 1024] __attribute__((aligned(16)));
static uint8_t input[65536];
static unsigned buffered;
static float **pcm;
static int left, position;
static stb_vorbis *active;
static int descriptor;
static unsigned base, index, length;

static unsigned file_offset(void)
{
    return base + index;
}

static int file_jump(unsigned at)
{
    if (at > length)
        return 0;
    if (at >= base && at - base <= buffered) {
        index = at - base;
        return 1;
    }
    if (ciel_seek(descriptor, at) < 0)
        return 0;
    base = at;
    index = buffered = 0;
    return 1;
}

static int file_read_bytes(uint8_t *dst, unsigned count)
{
    while (count) {
        if (index == buffered) {
            unsigned remaining = length - file_offset();
            if (!remaining)
                return 0;
            int n = ciel_read(descriptor, input, remaining < 8192 ? remaining : 8192);
            if (n <= 0)
                return 0;
            base += buffered;
            index = 0;
            buffered = n;
        }
        unsigned n = count < buffered - index ? count : buffered - index;
        memcpy(dst, input + index, n);
        count -= n;
        index += n;
        dst += n;
    }
    return 1;
}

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
    descriptor = -1;
    stb_vorbis_alloc alloc = {arena, sizeof(arena)};
    int fd = ciel_media_descriptor(&s->input);
    uint64_t size;
    if (fd >= 0 && !ciel_file_size(fd, &size) && size <= INT32_MAX && !ciel_seek(fd, 0)) {
        /* Pull directly from the file: a picture comment can be much
         * larger than both the push window and the decoder's arena. */
        descriptor = fd;
        base = index = 0;
        length = size;
        vorb decoder;
        vorbis_init(&decoder, &alloc);
        decoder.stream_len = length;
        if (!start_decoder(&decoder) || decoder.sample_rate < 8000 ||
            decoder.sample_rate > 48000 || !(active = vorbis_alloc(&decoder)))
            return -1;
        *active = decoder;
        s->sample_rate = active->sample_rate;
        s->channels = active->channels;
        s->frames_remaining = UINT32_MAX;
        return 0;
    }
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
        base = used;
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

static int prepare_ogg(ciel_sound_t *s, int fd)
{
    if (descriptor != fd)
        return 0;
    if (!vorbis_pump_first_frame(active))
        return -1;
    unsigned frames = stb_vorbis_stream_length_in_samples(active);
    if (frames && frames < UINT32_MAX)
        s->total = s->frames_remaining = frames;
    return 0;
}

static int seek_ogg(ciel_sound_t *s, int fd, unsigned frame)
{
    if (descriptor != fd || descriptor < 0 || s->total == UINT32_MAX ||
        (frame != s->total && !stb_vorbis_seek(active, frame)))
        return -1;
    s->frames_remaining = s->total - frame;
    return 0;
}

static int read_ogg(ciel_sound_t *s, int16_t *out, unsigned frames)
{
    if (descriptor >= 0) {
        float samples[2][256], *channels[] = {samples[0], samples[1]};
        if (frames > s->frames_remaining)
            frames = s->frames_remaining;
        if (!frames)
            return 0;
        int n = stb_vorbis_get_samples_float(active, s->channels, channels, frames > 256 ? 256 : frames);
        if (!n && s->frames_remaining != UINT32_MAX)
            return -1;
        for (int i = 0; i < n; i++) {
            out[2*i] = sample(samples[0][i]);
            out[2*i+1] = sample(samples[s->channels - 1][i]);
        }
        if (!n)
            s->frames_remaining = 0;
        else if (s->frames_remaining != UINT32_MAX)
            s->frames_remaining -= n;
        return n;
    }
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

AUDIO_PROVIDER(vorbis, identify, open_ogg, read_ogg, seek_ogg, close_ogg, prepare_ogg)
