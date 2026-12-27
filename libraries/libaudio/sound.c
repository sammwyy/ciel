#include <ciel/api.h>
#include <ciel/media.h>

int ciel_sound_open(media_read_fn read, void *ctx, ciel_sound_t *s)
{
    *s = (ciel_sound_t){ .input = { .read = read, .context = ctx } };
    s->codec = (const void *)ciel_media_find(CIEL_AUDIO, &s->input, &s->handle);
    if (!s->codec)
        return -1;
    if (!s->codec->open || !s->codec->read || !s->codec->close || s->codec->open(s)) {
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

int ciel_sound_open_file(int fd, ciel_sound_t *s)
{
    if (ciel_sound_open(read_file, (void *)(uintptr_t)fd, s))
        return -1;
    const ciel_audio_file_codec_t *file = (const void *)s->codec;
    if (s->codec->base.struct_size >= sizeof(*file) && file->prepare && file->prepare(s, fd)) {
        ciel_sound_close(s);
        return -1;
    }
    return 0;
}

int ciel_sound_read(ciel_sound_t *s, int16_t *data, unsigned frames)
{
    return s->codec && data && frames ? s->codec->read(s, data, frames) : -1;
}

int ciel_sound_seek(ciel_sound_t *s, int fd, unsigned frame)
{
    return s->codec && s->codec->seek && frame <= s->total ?
           s->codec->seek(s, fd, frame) : -1;
}

void ciel_sound_close(ciel_sound_t *s)
{
    if (s->codec) {
        s->codec->close(s);
        s->codec = 0;
        ciel_dlclose(s->handle);
    }
}
