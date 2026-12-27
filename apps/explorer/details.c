#include "explorer.h"
#include <ciel/media.h>
#include <ciel/string.h>

void describe_entry(entry_t *e)
{
    static const struct {
        const char *suffix, *icon, *type;
    } formats[] = {
        {".txt", "text", "Text file"}, {".md", "text", "Markdown"},
        {".log", "text", "Log file"}, {".ini", "settings", "INI config"},
        {".conf", "settings", "Config"}, {".c", "text", "C source"},
        {".h", "text", "C header"}, {".pdf", "file", "PDF document"},
        {".bmp", "image_file", "BMP image"}, {".png", "image_file", "PNG image"},
        {".jpg", "image_file", "JPEG image"}, {".jpeg", "image_file", "JPEG image"},
        {".webp", "image_file", "WebP image"}, {".wav", "audio_file", "WAV audio"},
        {".mp3", "audio_file", "MP3 audio"}, {".flac", "audio_file", "FLAC audio"},
        {".ogg", "audio_file", "Ogg audio"}, {".elf", "app", "Program"},
        {".so", "chip", "Library"}, {".so.1", "chip", "Library"},
        {".iso", "disk", "ISO image"}, {".img", "drive", "Disk image"},
        {".zip", "file", "ZIP archive"}, {".tar", "file", "TAR archive"}
    };
    bool folder = e->file.type == CIEL_DIRENT_DIR;
    e->type = folder ? "Folder" : "File";
    e->icon = folder ? "folder" : "file";
    if (folder)
        return;
    for (unsigned i = 0; i < sizeof(formats) / sizeof(*formats); i++) {
        if (has_suffix(e->file.name, formats[i].suffix)) {
            e->type = formats[i].type;
            e->icon = formats[i].icon;
            break;
        }
    }
}

void file_size(char out[24], uint64_t bytes)
{
    static const char *const units[] = {" B", " KiB", " MiB", " GiB", " TiB", " PiB", " EiB"};
    unsigned unit = 0, tenth = 0;
    while (bytes >= 1024) {
        tenth = ((unsigned)(bytes & 1023) * 10 + 512) >> 10;
        bytes >>= 10;
        unit++;
    }
    if (tenth == 10) {
        bytes++;
        tenth = 0;
    }
    ciel_u32(out, (uint32_t)bytes);
    size_t n = strlen(out);
    if (tenth && bytes < 100) {
        out[n++] = '.';
        out[n++] = '0' + tenth;
    }
    ciel_strlcpy(out + n, units[unit], 24 - n);
}

static int read_image(void *context, void *dst, unsigned length)
{
    return ciel_read(*(int *)context, dst, length);
}

/* Selection must not start a PCM stream or load a decoder. Read at most
 * one short header plus the start of the first frame after an ID3 tag. */
void audio_summary(browser_t *b, const char *path)
{
    uint8_t p[64];
    int fd = ciel_open(path);
    if (fd < 0)
        return;
    int n = ciel_read(fd, p, sizeof(p));
    if (n >= 10 && !memcmp(p, "ID3", 3) && !((p[6] | p[7] | p[8] | p[9]) & 0x80)) {
        unsigned skip = 10 + ((p[6] << 21) | (p[7] << 14) | (p[8] << 7) | p[9]);
        if (p[3] == 4 && (p[5] & 16))
            skip += 10;
        n = ciel_seek(fd, skip) < 0 ? -1 : ciel_read(fd, p, sizeof(p));
    }
    ciel_close(fd);
    unsigned hz = 0, channels = 0;
    if (n >= 22 && !memcmp(p, "fLaC", 4) && !(p[4] & 127)) {
        hz = p[18] << 12 | p[19] << 4 | p[20] >> 4;
        channels = 1 + ((p[20] >> 1) & 7);
    } else if (n >= 28 && !memcmp(p, "RIFF", 4) && !memcmp(p + 8, "WAVEfmt ", 8)) {
        channels = p[22] | p[23] << 8;
        hz = p[24] | p[25] << 8 | p[26] << 16 | (unsigned)p[27] << 24;
    } else if (n >= 44 && !memcmp(p, "OggS", 4) && !memcmp(p + 28, "\1vorbis", 7)) {
        channels = p[39];
        hz = p[40] | p[41] << 8 | p[42] << 16 | (unsigned)p[43] << 24;
    } else if (n >= 4 && p[0] == 255 && (p[1] & 0xe6) == 0xe2 && (p[1] & 24) != 8) {
        static const unsigned rates[] = {44100, 48000, 32000, 0};
        hz = rates[(p[2] >> 2) & 3] >> ((p[1] & 16) ? (p[1] & 8 ? 0 : 1) : 2);
        channels = p[3] >= 192 ? 1 : 2;
    }
    if (hz >= 8000 && hz <= 48000 && (channels == 1 || channels == 2)) {
        ciel_u32(b->audio, hz);
        ciel_strlcpy(b->audio + strlen(b->audio), channels == 1 ? " Hz mono" : " Hz 2ch",
                     sizeof(b->audio) - strlen(b->audio));
    }
}

void thumbnail(browser_t *b, const char *path, unsigned cache_bytes)
{
    /* The page cache occupies the start of the resizable arena. Keep the
     * decoder and the pixel tail out of ordinary directory windows. */
    if (b->pixels) {
        ciel_resize_arena(cache_bytes);
        b->pixels = NULL;
    }
    if (!path)
        return;
    int fd = ciel_open(path);
    if (fd < 0)
        return;
    int lib = ciel_dlopen("libimage.so.1");
    if (lib > 0) {
        __typeof__(&ciel_image_decode) decode = ciel_dlsym(lib, "ciel_image_decode");
        unsigned limit = CIEL_GUI_IMAGE_WIDTH * CIEL_GUI_IMAGE_HEIGHT;
        uint8_t *arena = decode ? ciel_resize_arena(cache_bytes + limit * 4) : NULL;
        if (arena) {
            uint32_t *pixels = (uint32_t *)(arena + cache_bytes);
            if (!decode(read_image, &fd, pixels, limit, &b->image_w, &b->image_h))
                b->pixels = pixels;
            unsigned used = b->pixels ? b->image_w * b->image_h * 4 : 0;
            ciel_resize_arena(cache_bytes + used);
        }
        ciel_dlclose(lib);
    }
    ciel_close(fd);
}
