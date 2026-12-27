#include <ciel/decoder.h>

/* Preserve the original auto-detect ABI, including explicit-fd seeking
 * for callers that supplied their own read callback. */
int ciel_sound_open(media_read_fn read, void *ctx, ciel_sound_t *s)
{
    return ciel_decoder_open(0, read, ctx, s);
}

int ciel_sound_open_file(int fd, ciel_sound_t *s)
{
    return ciel_decoder_open_file(0, fd, s);
}

int ciel_sound_read(ciel_sound_t *s, int16_t *data, unsigned frames)
{
    return ciel_decoder_read(s, data, frames);
}

int ciel_sound_seek(ciel_sound_t *s, int fd, unsigned frame)
{
    return s && s->codec && s->codec->seek && frame <= s->total ?
           s->codec->seek(s, fd, frame) : -1;
}

void ciel_sound_close(ciel_sound_t *s)
{
    ciel_decoder_close(s);
}
