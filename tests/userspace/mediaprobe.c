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
    return ciel_close(fd) ? 8 : 0;
}

static int read_frames(ciel_sound_t *s, int16_t *dst, unsigned count)
{
    while (count) {
        int n = ciel_sound_read(s, dst, count);
        if (n <= 0 || (unsigned)n > count)
            return -1;
        count -= n;
        dst += n * 2;
    }
    return 0;
}

/* Compare a cold, non-aligned seek with the same PCM reached sequentially. */
static int seek_probe(const char *path)
{
    int fd = ciel_open(path);
    ciel_sound_t sound;
    if (fd < 0 || ciel_sound_open_file(fd, &sound) ||
        sound.total == UINT32_MAX || sound.total < 2048)
        return 20;
    int16_t jumped[512], linear[512];
    unsigned target = sound.total - sound.total / 8 - 17;
    if (ciel_sound_seek(&sound, fd, target) || read_frames(&sound, jumped, 256))
        return 21;
    ciel_sound_close(&sound);
    if (ciel_seek(fd, 0) || ciel_sound_open_file(fd, &sound))
        return 22;
    while (target) {
        unsigned n = target < 256 ? target : 256;
        if (read_frames(&sound, linear, n))
            return 23;
        target -= n;
    }
    if (read_frames(&sound, linear, 256) || memcmp(jumped, linear, sizeof(linear)))
        return 24;
    ciel_sound_close(&sound);
    return ciel_close(fd) ? 25 : 0;
}

static int thumbnail(void *ctx, media_read_fn read, void *input)
{
    unsigned w, h;
    unsigned capacity = 192 * 192;
    uint32_t *art = ciel_resize_arena(capacity * 4);
    if (!art || ciel_image_thumbnail(read, input, art, capacity, &w, &h))
        return -1;
    for (unsigned i = 1; i < w * h; i++)
        if (art[i] != art[0])
            *(unsigned *)ctx = w;
    return 0;
}

static int check_art(char **argv)
{
    int fd = ciel_open(argv[2]);
    ciel_audio_tags_t tags;
    unsigned width = 0;
    int gain;
    ciel_replaygain_t levels;
    if (fd < 0 || ciel_audio_metadata_replaygain(fd, &tags, thumbnail, &width, &levels))
        return 30;
    if (levels.track != -625 || levels.album != 850 || levels.track_peak != 651234 ||
        levels.album_peak != 800000 || levels.present != (CIEL_GAIN_TRACK | CIEL_GAIN_ALBUM) ||
        ciel_audio_metadata_gain(fd, &tags, NULL, NULL, &gain) || gain != -625)
        return 34;
    if (strcmp(tags.artist, argv[3]) || strcmp(tags.title, "M\xc3\xbasica") || !tags.album[0])
        return 31;
    if (!width)
        return 32;
    ciel_sound_t sound;
    if (ciel_sound_open_file(fd, &sound))
        return 33;
    ciel_sound_close(&sound);
    return ciel_close(fd);
}

static int playlist_item(void *ctx, const char *name)
{
    unsigned *count = ctx;
    if (*count == 0 && !strcmp(name, "/tests/tone.mp3"))
        (*count)++;
    else if (*count == 1 && !strcmp(name, "/tests/tone.flac"))
        (*count)++;
    else
        *count = 99;
    return 0;
}

static int playlists(void)
{
    static const char *const samples[] = {
        "\xef\xbb\xbf#EXTM3U\r\n../tests/tone.mp3\nhttps://example.invalid/x\n/tests/tone.flac",
        "[playlist]\nFile1=../tests/tone.mp3\nTitle1=Test\nfile2=/tests/tone.flac\n"
    };
    for (int i = 0; i < 2; i++) {
        const char *path = i ? "/tmp/music.pls" : "/tmp/music.m3u8";
        if (ciel_replace_file(path, -1, samples[i], strlen(samples[i])))
            return 40;
        int fd = ciel_open(path);
        unsigned count = 0;
        if (fd < 0 || ciel_playlist_read(fd, "/tmp", i, playlist_item, &count) != 2 ||
            count != 2 || ciel_close(fd))
            return 41;
    }
    return 0;
}

static int equalizer(void)
{
    ciel_eq_t eq = {0};
    ciel_replaygain_t levels = {.track = -625, .album = 850, .album_peak = 800000,
                                .track_peak = 500000, .present = CIEL_GAIN_TRACK};
    if (ciel_replaygain_db(&levels, 0) || ciel_replaygain_db(&levels, CIEL_GAIN_ALBUM) != -625)
        return 94;
    levels.present |= CIEL_GAIN_ALBUM;
    int album = ciel_replaygain_db(&levels, CIEL_GAIN_ALBUM);
    int16_t peak[] = {26214, -26214};
    ciel_audio_equalize(&eq, peak, 1, 44100, album, 0, 0, 0);
    if (album < 190 || album > 194 || peak[0] < 32600 || peak[1] != -peak[0])
        return 95;
    levels.album = 0;
    if (ciel_replaygain_db(&levels, CIEL_GAIN_ALBUM) || ciel_replaygain_db(&levels, CIEL_GAIN_TRACK) != -625)
        return 96;
    int16_t pair[] = {32767, -32768};
    ciel_audio_equalize(&eq, pair, 1, 44100, 0, 0, 0, 0);
    if (pair[0] != 32767 || pair[1] != -32768)
        return 90;
    ciel_audio_equalize(&eq, pair, 1, 44100, -625, 0, 0, 0);
    if (pair[0] < 15900 || pair[0] > 16000 || pair[1] != -pair[0]-1)
        return 91;
    ciel_audio_equalize(&eq, pair, 1, 44100, 1800, 0, 0, 0);
    if (pair[0] != 32767 || pair[1] != -32768)
        return 92;
    int16_t signal[512];
    for (int i = 0; i < 256; i++) {
        signal[2*i] = 1000;
        signal[2*i+1] = i % 2 ? -1000 : 1000;
    }
    ciel_audio_equalize(&eq, signal, 128, 48000, 0, 6, 0, -6);
    ciel_audio_equalize(&eq, signal + 256, 128, 48000, 0, 6, 0, -6);
    return signal[510] > 1950 && signal[511] < -500 && signal[511] > -650 ? 0 : 93;
}

static int previews(int publish)
{
    const char *path = "/tmp/preview.bin";
    if (publish && ciel_replace_file(path, -1, "a", 1))
        return 81;
    int fd = ciel_open(path);
    unsigned w, h;
    if (fd < 0)
        return 82;
    const uint32_t source[] = {0xff112233, 0xff445566};
    if (publish)
        return ciel_preview_put(fd, source, 2, 1) ? 83 : 0;
    if (!ciel_preview_get(fd, pixels, 1, &w, &h) || pixels[0] ||
        ciel_preview_get(fd, pixels, 2, &w, &h) || w != 2 || h != 1 ||
        memcmp(pixels, source, sizeof(source)))
        return 84;
    if (ciel_replace_file(path, fd, "b", 1) ||
        ciel_preview_get(fd, pixels, 2, &w, &h) != CIEL_ERR_NOT_FOUND)
        return 85;
    return ciel_close(fd);
}

static int scaled_images(void)
{
    unsigned w, h;
    uint32_t *out = pixels;
    const char *files[] = {"/tests/rows.png", "/tests/dot.webp"};
    for (int i = 0; i < 2; i++) {
        int fd = ciel_open(files[i]);
        if (fd < 0 || ciel_image_load_limit(fd, &out, &w, &h, 63) != CIEL_ERR_MESSAGE_SIZE ||
            out != pixels || ciel_close(fd))
            return 94 + i;
    }
    int fd = ciel_open("/tests/rows.png");
    if (fd < 0 || ciel_image_fit_stream(read_bytes, &fd, pixels, 128, 96, &w, &h) ||
        w != 128 || h != 64 || ciel_close(fd))
        return 90;
    for (unsigned y = 0; y < h; y++)
        for (unsigned x = 0; x < w; x++) {
            uint32_t expected = (255 - y*4) << 24 | (x*8 % 64) << 16 | (y*8 % 256) << 8 | (x % 8);
            if (pixels[y*w+x] != expected)
                return 91;
        }
    fd = ciel_open("/apps/media_player.app/assets/cover.jpg");
    if (fd < 0 || ciel_image_fit_stream(read_bytes, &fd, pixels, 13, 11, &w, &h) ||
        w != 11 || h != 11 || ciel_close(fd))
        return 92;
    for (unsigned i = 0; i < w*h; i++)
        if (pixels[i] >> 24 != 255)
            return 93;
    return 0;
}

static int brush(void)
{
    char path[CIEL_PATH_MAX];
    uint32_t *original = NULL;
    for (int i = 0; i < 2; i++) {
        if (ciel_path(CIEL_PATH_PICTURES, i ? "copy.webp" : "original.png", path, sizeof(path)))
            return 10;
        int fd = ciel_open(path);
        unsigned w, h;
        uint32_t *data;
        if (fd < 0 || ciel_image_load(fd, &data, &w, &h) || w != 512 || h != 320)
            return 11 + i;
        if (ciel_image_fit(fd, pixels, 128, 96, &w, &h) || w != 128 || h != 80)
            return 13 + i;
        ciel_close(fd);
        unsigned ink = 0;
        for (int j = 0; j < 512 * 320; j++) {
            if (data[j] >> 24) {
                if (data[j] != 0x803979cc)
                    return 15 + i;
                ink++;
            }
            if (i && original[j] && (data[j] != original[j] || j + 60 >= 512 * 320 ||
                data[j + 60] != original[j]))
                return 17;
        }
        if (ink != (i ? 74u : 37u))
            return 18 + i;
        original = data;
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "brush"))
        return brush();
    if (argc == 2 && !strcmp(argv[1], "scaled"))
        return scaled_images();
    if (argc == 2 && !strcmp(argv[1], "eq"))
        return equalizer();
    if (argc == 2 && !strcmp(argv[1], "publish"))
        return previews(1);
    if (argc == 2 && !strcmp(argv[1], "consume"))
        return previews(0);
    if (argc == 2 && !strcmp(argv[1], "playlists"))
        return playlists();
    if (argc == 4 && !strcmp(argv[1], "art"))
        return check_art(argv);
    if (argc == 3 && !strcmp(argv[1], "seek"))
        return seek_probe(argv[2]);
    unsigned w, h;
    int fd = ciel_open("/apps/image_viewer.app/assets/demo.bmp");
    if (fd < 0 || ciel_image_decode(read_bytes, &fd, pixels, 128 * 96, &w, &h) ||
        w != 128 || h != 96 || ciel_seek(fd, 0) ||
        bmp_decode(read_bytes, &fd, direct, 128 * 96, &w, &h) ||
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
