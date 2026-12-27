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
