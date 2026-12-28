#include "files.h"
#include <ciel/api.h>
#include <ciel/media.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum format output_format(const char *path)
{
    const char *dot = strrchr(path, '.');
    if (!dot)
        return UNKNOWN;
    char ext[6];
    if (strlcpy(ext, dot + 1, sizeof(ext)) >= sizeof(ext))
        return UNKNOWN;
    for (char *p = ext; *p; p++)
        if (*p >= 'A' && *p <= 'Z')
            *p += 'a' - 'A';
    if (!strcmp(ext, "png"))
        return PNG;
    if (!strcmp(ext, "webp"))
        return WEBP;
    if (!strcmp(ext, "bmp"))
        return BMP;
    return UNKNOWN;
}

int read_image(const char *path, image_t *image, int *source)
{
    int fd = ciel_open(path);
    if (fd < 0)
        return fd;
    unsigned w, h;
    uint32_t *pixels = NULL;
    int rc = ciel_image_load(fd, &pixels, &w, &h);
    if (!rc && ciel_file_current(path, fd) != 1)
        rc = CIEL_ERR_BUSY;
    if (rc)
        free(pixels);
    else
        *image = (image_t){w, h, pixels};
    if (rc || !source)
        ciel_close(fd);
    else
        *source = fd;
    return rc;
}

typedef struct {
    int fd, error;
    unsigned remaining;
} output_t;

static int push(void *ctx, const void *buf, unsigned n)
{
    output_t *out = ctx;
    const uint8_t *p = buf;
    if (n > out->remaining)
        return out->error = CIEL_ERR_MESSAGE_SIZE;
    out->remaining -= n;
    while (n) {
        int written = ciel_write(out->fd, p, n);
        if (written <= 0)
            return out->error = written ? written : CIEL_ERR_IO;
        p += written;
        n -= written;
    }
    return 0;
}

int write_image(const char *path, int expected, image_t image)
{
    char temp[CIEL_PATH_MAX];
    const char *name = strrchr(path, '/');
    if (!name || name - path + 24 >= CIEL_PATH_MAX)
        return CIEL_ERR_NAME_TOO_LONG;
    int dir = name - path + 1;
    memcpy(temp, path, dir);
    snprintf(temp + dir, sizeof(temp) - dir, ".brush-%u", ciel_getpid());
    enum format format = output_format(path);
    /* Do not publish a compressed file larger than the decoder's input budget. */
    output_t out = {ciel_open_flags(temp, CIEL_O_RDWR | CIEL_O_STAGED), 0,
                    format == BMP ? UINT32_MAX : 8 * 1024 * 1024};
    if (out.fd < 0)
        return out.fd;
    int rc = encode(image, format, push, &out) ? (out.error ? out.error : CIEL_ERR_IO)
                                               : ciel_publish_file(path, expected, out.fd);
    if (rc)
        ciel_close(out.fd);
    return rc;
}

/* Explorer and other Brush instances understand the same clipboard paths.
 * Only the current selection is stored, as a lossless per-user cache file. */
int copy_image(image_t image, rect_t selection)
{
    char path[CIEL_PATH_MAX];
    if (ciel_path(CIEL_APP_CACHE, "Selection.png", path, sizeof(path)))
        return CIEL_ERR_IO;
    int expected = ciel_open(path);
    if (expected < 0 && expected != CIEL_ERR_NOT_FOUND)
        return expected;
    bool all = selection.w == image.w && selection.h == image.h;
    image_t part = all ? image : extract(image, selection);
    int rc = part.pixels ? write_image(path, expected < 0 ? -1 : expected, part) : CIEL_ERR_NO_MEMORY;
    if (!all)
        free(part.pixels);
    if (expected >= 0)
        ciel_close(expected);
    return rc ? rc : ciel_clipboard_set(path, strlen(path) + 1, CIEL_CLIPBOARD_FILE_COPY);
}

int clipboard_image(image_t *image)
{
    char paths[CIEL_CLIPBOARD_MAX + 1];
    unsigned kind;
    int n = ciel_clipboard_get(paths, sizeof(paths) - 1, &kind);
    if (n <= 0 || paths[0] != '/' ||
        (kind != CIEL_CLIPBOARD_FILE_COPY && kind != CIEL_CLIPBOARD_FILE_MOVE &&
         kind != CIEL_CLIPBOARD_TEXT))
        return CIEL_ERR_INVALID;
    paths[n] = 0;
    return read_image(paths, image, NULL);
}
