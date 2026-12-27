#include <ciel/api.h>
#include <ciel/decoder.h>
#include "internal.h"

int ciel_decoder_open(const ciel_audio_codec_t *codec, media_read_fn read, void *ctx, ciel_sound_t *s)
{
    if (!s)
        return -1;
    *s = (ciel_sound_t){ .input = { .read = read, .context = ctx } };
    if (codec) {
        const ciel_provider_t *p = &codec->base;
        if (p->abi_version != 1 || p->struct_size < sizeof(*codec) ||
            !(p->capabilities & CIEL_DECODE) || !p->identify || media_probe_prefix(&s->input) ||
            !p->identify(s->input.prefix, s->input.size))
            return -1;
    } else
        codec = (const void *)ciel_media_find(CIEL_AUDIO, &s->input, &s->handle);
    if (!codec)
        return -1;
    s->codec = codec;
    if (!codec->open || !codec->read || !codec->close || codec->open(s)) {
        if (s->handle > 0)
            ciel_dlclose(s->handle);
        s->codec = 0;
        return -1;
    }
    s->total = s->frames_remaining;
    return 0;
}

static int read_file(void *context, void *data, unsigned length)
{
    return ciel_read((int)(uintptr_t)context, data, length);
}

int ciel_media_descriptor(const ciel_input_t *input)
{
    return input && input->read == read_file ? (int)(uintptr_t)input->context : -1;
}

int ciel_decoder_open_file(const ciel_audio_codec_t *codec, int fd, ciel_sound_t *s)
{
    if (ciel_decoder_open(codec, read_file, (void *)(uintptr_t)fd, s))
        return -1;
    const ciel_audio_file_codec_t *file = (const void *)s->codec;
    if (s->codec->base.struct_size >= sizeof(*file) && file->prepare && file->prepare(s, fd)) {
        ciel_decoder_close(s);
        return -1;
    }
    return 0;
}

int ciel_decoder_read(ciel_sound_t *s, int16_t *data, unsigned frames)
{
    return s && s->codec && data && frames ? s->codec->read(s, data, frames) : -1;
}

int ciel_decoder_seek(ciel_sound_t *s, unsigned frame)
{
    if (!s || s->input.read != read_file || !s->codec || !s->codec->seek ||
        s->total == UINT32_MAX || frame > s->total)
        return -1;
    return s->codec->seek(s, (int)(uintptr_t)s->input.context, frame);
}

void ciel_decoder_close(ciel_sound_t *s)
{
    if (s && s->codec) {
        s->codec->close(s);
        s->codec = 0;
        if (s->handle > 0)
            ciel_dlclose(s->handle);
        s->handle = 0;
    }
}
