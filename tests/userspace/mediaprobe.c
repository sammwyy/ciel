#include <ciel/api.h>
#include <ciel/bmp.h>
#include <ciel/media.h>
#include <ciel/string.h>

static uint32_t pixels[128 * 96], direct[128 * 96];
static int read_bytes(void *ctx, void *dst, unsigned n)
{
    return ciel_read(*(int *)ctx, dst, n > 137 ? 137 : n);
}

static int decode(const char *path)
{
    ciel_handler_t handler;
    if (ciel_handler(CIEL_DOCUMENT, path, CIEL_DEFAULT_HANDLER, &handler) != 1 ||
        strcmp(handler.app.id, "org.ciel.media_player"))
        return 1;
    int fd = ciel_open(path);
    ciel_sound_t sound;
    if (fd < 0 || ciel_sound_open(read_bytes, &fd, &sound) || sound.sample_rate != 22050)
        return 2;
    unsigned frames = 0, peak = 0;
    int16_t pcm[256];
    int n;
    while ((n = ciel_sound_read(&sound, pcm, 128)) > 0) {
        frames += n;
        if (n > 128 || frames > 6500)
            return 3;
        for (int i = 0; i < n; i++) {
            peak |= pcm[2*i];
            if (sound.channels == 1 && pcm[2*i] != pcm[2*i+1])
                return 4;
        }
    }
    ciel_sound_close(&sound);
    if (n || frames < 2000 || !peak)
        return 5;
    if (memcmp(path + strlen(path) - 3, "ogg", 3)) {
        if (ciel_seek(fd, 0) || ciel_sound_open_file(fd, &sound) || sound.total != frames)
            return 6;
        int16_t reference[256];
        if (ciel_sound_read(&sound, reference, 128) != 128 ||
            ciel_sound_seek(&sound, fd, frames - 31) ||
            ciel_sound_read(&sound, pcm, 128) != 31 || sound.frames_remaining ||
            ciel_sound_seek(&sound, fd, 17) || ciel_sound_read(&sound, pcm, 111) != 111 ||
            memcmp(reference + 34, pcm, 111 * 4))
            return 7;
        ciel_sound_close(&sound);
    }
    return ciel_close(fd) ? 8 : 0;
}

int main(int argc, char **argv)
{
    (void)argv;
    unsigned w, h;
    int fd = ciel_open("/apps/image_viewer.app/assets/demo.bmp");
    if (fd < 0 || ciel_image_decode(read_bytes, &fd, pixels, 128 * 96, &w, &h) ||
        w != 128 || h != 96 || ciel_seek(fd, 0) ||
        ciel_bmp_decode(read_bytes, &fd, direct, 128 * 96, &w, &h) ||
        memcmp(pixels, direct, sizeof(pixels)) || ciel_close(fd))
        return 2;
    if (argc > 1)
        return 0;
    const char *paths[] = {"/tests/dot.png", "/tests/dot.jpg", "/tests/dot.webp"};
    for (unsigned i = 0; i < 3; i++) {
        fd = ciel_open(paths[i]);
        if (fd < 0 || ciel_image_decode(read_bytes, &fd, pixels, 64, &w, &h) ||
            w != 8 || h != 8 || (pixels[0] >> 24) != 255 || ciel_close(fd))
            return 3 + i;
    }
    const char *songs[] = {"/tests/tone.ogg", "/tests/tone.mp3", "/tests/tone.flac"};
    for (unsigned i = 0; i < 3; i++) {
        int error = decode(songs[i]);
        if (error)
            return 10 * (i + 1) + error;
    }
    return 0;
}
