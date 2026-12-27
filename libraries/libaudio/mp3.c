#include <ciel/api.h>
#include <ciel/media.h>
#include <ciel/string.h>
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_ONLY_MP3
#define MINIMP3_NO_SIMD
#include "../../third_party/minimp3/minimp3.h"

/* One stream per loaded provider, like the Vorbis backend. Keep complete
 * frames and bit reservoir state even for tiny reads from the PCM client. */
enum { POINTS = 512, PREROLL = 16 };
static struct {
    mp3dec_t decoder;
    uint8_t data[8192];
    int16_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
    unsigned head, used, offset, frames;
    uint8_t header[4];
    unsigned points[POINTS], stride, count, samples;
    unsigned cbr, byte_at, number;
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
    if (stream.head) {
        memmove(stream.data, stream.data + stream.head, stream.used);
        stream.head = 0;
    }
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

static void remember(unsigned number, unsigned at)
{
    if (number != stream.count * stream.stride)
        return;
    if (stream.count == POINTS) {
        stream.stride *= 2;
        stream.count /= 2;
        for (unsigned i = 1; i < stream.count; i++)
            stream.points[i] = stream.points[2*i];
    }
    stream.points[stream.count++] = at;
}

static int next_frame(ciel_sound_t *s)
{
    /* Bound resynchronization on corrupt input. */
    for (unsigned attempt = 0; attempt < 16; attempt++) {
        if (stream.used < 4096 && refill(s))
            return -1;
        if (!stream.used || (stream.eof && stream.used == 128 &&
                             !memcmp(stream.data + stream.head, "TAG", 3))) {
            s->frames_remaining = 0;
            return 0;
        }
        mp3dec_frame_info_t info = {0};
        int n = mp3dec_decode_frame(&stream.decoder, stream.data + stream.head,
                                    stream.used, stream.pcm, &info);
        if (info.frame_bytes <= 0 || (unsigned)info.frame_bytes > stream.used)
            return -1;
        stream.used -= info.frame_bytes;
        stream.head += info.frame_bytes;
        stream.byte_at += info.frame_bytes;
        if (!n)
            continue;
        if (info.layer != 3 || info.hz < 8000 || info.hz > 48000 ||
            (s->sample_rate && s->sample_rate != (unsigned)info.hz))
            return -1;
        s->channels = info.channels;
        s->sample_rate = info.hz;
        stream.offset = 0;
        stream.frames = n;
        remember(++stream.number, stream.byte_at);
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
        stream.points[0] = skip;
        while (skip) {
            unsigned want = skip < sizeof(stream.data) ? skip : sizeof(stream.data);
            int n = ciel_media_read(&s->input, stream.data, want);
            if (n <= 0 || (unsigned)n > want)
                return -1;
            skip -= n;
        }
    }
    if (refill(s))
        return -1;
    int free_size = 0, bytes = 0;
    int off = mp3d_find_frame(stream.data, stream.used, &free_size, &bytes);
    if (bytes < 4 || off < 0 || (unsigned)(off + bytes) > stream.used)
        return -1;
    const uint8_t *h = stream.data + off;
    memcpy(stream.header, h, 4);
    stream.samples = hdr_frame_samples(h);
    stream.count = 1;
    stream.stride = 32;
    s->frames_remaining = UINT32_MAX;
    /* Xing/Info is a metadata frame, not part of the advertised PCM count. */
    int tag = 4 + (HDR_IS_FRAME_576(h) ? (HDR_IS_MONO(h) ? 9 : 17) :
                                         (HDR_IS_MONO(h) ? 17 : 32));
    if (tag + 12 <= bytes && (!memcmp(h + tag, "Xing", 4) || !memcmp(h + tag, "Info", 4))) {
        const uint8_t *p = h + tag + 8;
        unsigned count = (unsigned)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
        if ((p[-1] & 1) && count && count < UINT32_MAX / stream.samples) {
            s->frames_remaining = count * stream.samples;
            if (!memcmp(h + tag, "Info", 4))
                stream.cbr = hdr_bitrate_kbps(h);
        }
        off += bytes;
    }
    stream.points[0] += off;
    stream.byte_at = stream.points[0];
    stream.head = off;
    stream.used -= off;
    if (next_frame(s) != 1)
        return -1;
    stream.active = 1;
    return 0;
}

static int restart(ciel_sound_t *s, int fd, unsigned at)
{
    if (ciel_seek(fd, at) < 0)
        return -1;
    s->input.pos = s->input.size;
    stream.byte_at = at;
    stream.number = 0;
    stream.eof = stream.head = stream.used = stream.frames = 0;
    memset(&stream.decoder, 0, sizeof(stream.decoder));
    return 0;
}

/* Info declares constant bitrate. Padding shifts the ideal byte boundary
 * slightly; validate a run of frames before trusting the estimate. */
static int jump_cbr(ciel_sound_t *s, int fd, unsigned goal)
{
    unsigned rate = s->sample_rate;
    unsigned scale = stream.samples * stream.cbr * 125;
    unsigned rem = scale % rate;
    unsigned padding = goal / rate * rem + (goal % rate) * rem / rate;
    uint64_t at = stream.points[0] + (uint64_t)goal * (scale / rate) + padding;
    if (at < 4 || at > UINT32_MAX - sizeof(stream.data) ||
        restart(s, fd, at - 4) || refill(s))
        return 0;
    for (unsigned i = 0; i <= 8; i++) {
        unsigned pos = i, count = 0;
        while (count < 3 && pos + 4 <= stream.used) {
            const uint8_t *h = stream.data + pos;
            if (!hdr_compare(stream.header, h) || hdr_bitrate_kbps(h) != stream.cbr)
                break;
            pos += hdr_frame_bytes(h, 0) + hdr_padding(h);
            count++;
        }
        if (count == 3 && pos <= stream.used) {
            stream.head = i;
            stream.used -= i;
            stream.byte_at += i;
            stream.number = goal;
            return 1;
        }
    }
    return 0;
}

/* Walk frame headers, not PCM. Keep a sparse seek table even for long
 * variable-rate files; double the interval instead of growing the table. */
static int locate(ciel_sound_t *s, int fd, unsigned goal, unsigned *reached)
{
    unsigned slot = goal / stream.stride;
    if (slot >= stream.count)
        slot = stream.count - 1;
    unsigned at = stream.points[slot], number = slot * stream.stride;
    if (stream.cbr && goal - number > stream.stride && jump_cbr(s, fd, goal)) {
        *reached = goal;
        return 0;
    }
    if (restart(s, fd, at))
        return -1;
    while (number < goal) {
        if (stream.used < 4096 && refill(s))
            return -1;
        const uint8_t *h = stream.data + stream.head;
        if (stream.used < 4 || !hdr_compare(stream.header, h))
            break;
        unsigned bytes = hdr_frame_bytes(h, 0) + hdr_padding(h);
        if (bytes < 4 || bytes > stream.used || at > UINT32_MAX - bytes)
            break;
        stream.head += bytes;
        stream.used -= bytes;
        at += bytes;
        number++;
        remember(number, at);
    }
    stream.number = number;
    stream.byte_at = at;
    *reached = number;
    return 0;
}

static int prepare_mp3(ciel_sound_t *s, int fd)
{
    if (s->total != UINT32_MAX || HDR_IS_FREE_FORMAT(stream.header))
        return 0;
    unsigned frames;
    if (locate(s, fd, UINT32_MAX / stream.samples, &frames) ||
        restart(s, fd, stream.points[0]) || next_frame(s) != 1)
        return -1;
    if (frames && frames < UINT32_MAX / stream.samples)
        s->total = s->frames_remaining = frames * stream.samples;
    return 0;
}

static int seek_mp3(ciel_sound_t *s, int fd, unsigned frame)
{
    if (s->total == UINT32_MAX)
        return -1;
    if (frame == s->total) {
        s->frames_remaining = 0;
        return 0;
    }
    unsigned goal = frame / stream.samples;
    unsigned start = goal > PREROLL ? goal - PREROLL : 0, reached;
    if (locate(s, fd, start, &reached) || reached != start)
        return -1;
    /* Cold reservoir frames may consume bytes but produce no samples. */
    for (unsigned i = start; i < goal; i++) {
        if (stream.used < 4096 && refill(s))
            return -1;
        mp3dec_frame_info_t info = {0};
        mp3dec_decode_frame(&stream.decoder, stream.data + stream.head, stream.used,
                            stream.pcm, &info);
        if (info.frame_bytes <= 0 || info.frame_offset || (unsigned)info.frame_bytes > stream.used)
            return -1;
        stream.head += info.frame_bytes;
        stream.used -= info.frame_bytes;
        stream.byte_at += info.frame_bytes;
        remember(++stream.number, stream.byte_at);
    }
    if (next_frame(s) != 1 || stream.frames != stream.samples)
        return -1;
    stream.offset = frame % stream.samples;
    stream.frames -= stream.offset;
    s->frames_remaining = s->total - frame;
    return 0;
}

static int read_mp3(ciel_sound_t *s, int16_t *out, unsigned count)
{
    if (!s->frames_remaining)
        return 0;
    if (!stream.frames) {
        int result = next_frame(s);
        if (result <= 0)
            return result;
    }
    if (count > stream.frames)
        count = stream.frames;
    if (count > s->frames_remaining)
        count = s->frames_remaining;
    for (unsigned i = 0; i < count; i++) {
        unsigned j = stream.offset++ * s->channels;
        out[2*i] = stream.pcm[j];
        out[2*i+1] = stream.pcm[j + s->channels - 1];
    }
    stream.frames -= count;
    if (s->frames_remaining != UINT32_MAX)
        s->frames_remaining -= count;
    return count;
}

static void close_mp3(ciel_sound_t *s)
{
    (void)s;
    stream.active = 0;
}

const ciel_provider_t *ciel_audio_codec_v1(void)
{
    static const ciel_audio_file_codec_t table = {
        {{1, sizeof(table), CIEL_DECODE, identify}, open_mp3, read_mp3, seek_mp3, close_mp3},
        prepare_mp3
    };
    return &table.codec.base;
}
