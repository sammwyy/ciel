#include <ciel/api.h>
#include <ciel/decoder.h>
#include <ciel/string.h>

/* Build once per codec through the public SDK, without -laudio. */
static int read_bytes(void *ctx, void *out, unsigned size)
{
    return ciel_read(*(int *)ctx, out, size > 17 ? 17 : size);
}

int main(int argc, char **argv)
{
    if (argc != 3)
        return 1;
    const ciel_audio_codec_t *codec = CODEC();
    ciel_sound_t s;
    int fd = ciel_open(argv[2]);
    if (!codec || fd < 0 || !ciel_decoder_open_file(codec, fd, &s) || ciel_close(fd))
        return 2; /* An explicit codec must not fall back to discovery. */
    fd = ciel_open(argv[1]);
    int16_t reference[256], decoded[256];
    if (fd < 0 || ciel_decoder_open(codec, read_bytes, &fd, &s) ||
        s.codec != codec || s.handle || !ciel_decoder_seek(&s, 0) ||
        ciel_decoder_read(&s, reference, 128) != 128)
        return 3;
    ciel_decoder_close(&s);
    if (ciel_seek(fd, 0) || ciel_decoder_open_file(codec, fd, &s) ||
        s.codec != codec || s.handle || s.total < 128 || s.total == UINT32_MAX)
        return 4;
    if (!ciel_decoder_seek(&s, s.total + 1) || ciel_decoder_seek(&s, 17) ||
        ciel_decoder_read(&s, decoded, 111) != 111 || s.frames_remaining != s.total - 128 ||
        memcmp(reference + 34, decoded, 111 * 4))
        return 5;
    ciel_decoder_close(&s);
    return ciel_close(fd) ? 6 : 0;
}
