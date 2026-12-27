#include <ciel/wav.h>
#include <ciel/api.h>
#include "provider.h"

static uint16_t le16(const uint8_t *bytes)
{
    return (uint16_t)bytes[0] | ((uint16_t)bytes[1] << 8);
}

static uint32_t le32(const uint8_t *bytes)
{
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
           ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

static int exact(ciel_wav_reader_t read, void *context,
                 uint8_t *bytes, unsigned length)
{
    while (length) {
        int got = read(context, bytes, length);
        if (got <= 0 || (unsigned)got > length)
            return -1;
        bytes += got;
        length -= (unsigned)got;
    }
    return 0;
}

static int open_wave(ciel_wav_reader_t read, void *context, ciel_wav_t *wav, unsigned *offset)
{
    if (!read || !wav)
        return -1;
    uint8_t buf[512];
    if (exact(read, context, buf, 12) || le32(buf) != 0x46464952 ||
        le32(buf+8) != 0x45564157 || le32(buf+4) < 4)
        return -1;
    unsigned left = le32(buf+4) - 4, pos = 12, channels = 0, rate = 0;
    /* INFO, ID3 and padding can precede PCM. Keep callback input bounded
     * and remember the actual data position for descriptor-based seeks. */
    for (unsigned i = 0; i < 512 && left >= 8; i++) {
        if (exact(read, context, buf, 8))
            return -1;
        left -= 8;
        pos += 8;
        unsigned type = le32(buf), n = le32(buf+4);
        if (n > left)
            return -1;
        if (type == 0x61746164) { /* data */
            if (!channels || !n || n % (channels * 2))
                return -1;
            *wav = (ciel_wav_t){rate, n / (channels * 2), channels};
            *offset = pos;
            return 0;
        }
        n += n & 1;
        if (n > left || n > 3 * 1024 * 1024 || pos + n > 3 * 1024 * 1024)
            return -1;
        left -= n;
        pos += n;
        if (type == 0x20746d66) { /* fmt */
            if (channels || le32(buf+4) < 16 || exact(read, context, buf, 16))
                return -1;
            channels = le16(buf+2);
            rate = le32(buf+4);
            if (le16(buf) != 1 || (channels != 1 && channels != 2) ||
                le16(buf+14) != 16 || rate < 8000 || rate > 48000 || le16(buf+12) != channels * 2)
                return -1;
            n -= 16;
        }
        while (n) {
            unsigned part = n > sizeof(buf) ? sizeof(buf) : n;
            if (exact(read, context, buf, part))
                return -1;
            n -= part;
        }
    }
    return -1;
}

int ciel_wav_open(ciel_wav_reader_t read, void *context, ciel_wav_t *wav)
{
    unsigned offset;
    return open_wave(read, context, wav, &offset);
}

int ciel_wav_read(ciel_wav_reader_t read, void *context, ciel_wav_t *wav,
                   int16_t *stereo, unsigned capacity_frames)
{
    if (!read || !wav || !stereo || !capacity_frames)
        return -1;
    unsigned frames = capacity_frames;
    if (frames > wav->frames_remaining)
        frames = wav->frames_remaining;
    if (frames > 256)
        frames = 256;
    if (!frames)
        return 0;
    uint8_t input[1024];
    unsigned frame_bytes = wav->channels * 2;
    if (exact(read, context, input, frames * frame_bytes) < 0)
        return -1;
    for (unsigned i = 0; i < frames; i++) {
        int16_t left = (int16_t)le16(input + i * frame_bytes);
        int16_t right = wav->channels == 2 ?
            (int16_t)le16(input + i * frame_bytes + 2) : left;
        stereo[i * 2] = left;
        stereo[i * 2 + 1] = right;
    }
    wav->frames_remaining -= frames;
    return (int)frames;
}

static int identify(const uint8_t *p, unsigned n)
{
    return n >= 44 && le32(p) == 0x46464952 && le32(p + 8) == 0x45564157;
}

static int open_pcm(ciel_sound_t *s)
{
    ciel_wav_t wav;
    unsigned offset;
    if (open_wave(ciel_media_read, &s->input, &wav, &offset))
        return -1;
    s->state = (void *)(uintptr_t)offset;
    s->channels = wav.channels;
    s->sample_rate = wav.sample_rate;
    s->frames_remaining = wav.frames_remaining;
    return 0;
}

static int read_pcm(ciel_sound_t *s, int16_t *dst, unsigned frames)
{
    ciel_wav_t wav = {s->sample_rate, s->frames_remaining, s->channels};
    int n = ciel_wav_read(ciel_media_read, &s->input, &wav, dst, frames);
    s->frames_remaining = wav.frames_remaining;
    return n;
}

static int seek_pcm(ciel_sound_t *s, int fd, unsigned frame)
{
    if (ciel_seek(fd, (uintptr_t)s->state + (uint64_t)frame * s->channels * 2) < 0)
        return -1;
    s->input.pos = s->input.size;
    s->frames_remaining = s->total - frame;
    return 0;
}

static void close_pcm(ciel_sound_t *s) { (void)s; }

AUDIO_PROVIDER(wav, identify, open_pcm, read_pcm, seek_pcm, close_pcm, 0)
