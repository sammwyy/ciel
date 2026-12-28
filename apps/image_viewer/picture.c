#include "picture.h"
#include <ciel/media.h>
#include <stdlib.h>
#include <string.h>

const char *picture_name(const picture_t *picture)
{
    const char *slash = strrchr(picture->path, '/');
    return slash ? slash + 1 : picture->path;
}

static unsigned pixel_budget(const picture_t *picture)
{
    ciel_load_info_t info;
    unsigned minimum = CIEL_GUI_IMAGE_WIDTH * CIEL_GUI_IMAGE_HEIGHT;
    if (ciel_loadinfo(&info) || info.memory_free_kib <= 512)
        return minimum;
    /* Reserve two frames for zooming. A reload already accounts for the
     * visible tiles, and releases the old pixels before the next frame. */
    unsigned held = picture->width * picture->height / 256;
    ciel_memory_info_t memory;
    if (!ciel_process_memory(ciel_getpid(), &memory))
        held += memory.graphics_kib;
    unsigned reserve = held < 1536 ? 2048 - held : 512;
    unsigned room = info.memory_free_kib > reserve ? info.memory_free_kib - reserve : 0;
    return room < minimum / 256 ? minimum : room * 256;
}

const char *picture_open(picture_t *picture, const char *path)
{
    int fd = ciel_open(path);
    if (fd < 0)
        return ciel_strerror(fd);

    /* Keep the visible picture intact until every row of its replacement has decoded. */
    picture_t next = {0};
    unsigned budget = pixel_budget(picture);
    int rc = ciel_image_load_limit(fd, &next.pixels, &next.width, &next.height, budget);
    unsigned w = CIEL_GUI_IMAGE_WIDTH, h = CIEL_GUI_IMAGE_HEIGHT;
    if (rc == CIEL_ERR_NO_MEMORY || rc == CIEL_ERR_MESSAGE_SIZE) {
        bool large = budget >= 512 * 320;
        unsigned max_w = large ? 512 : w, max_h = large ? 320 : h;
        next.pixels = malloc(max_w * max_h * sizeof(*next.pixels));
        rc = CIEL_ERR_NO_MEMORY;
        if (next.pixels && !ciel_image_fit(fd, next.pixels, max_w, max_h,
                                           &next.width, &next.height)) {
            next.preview = true;
            rc = 0;
        }
    }
    if (!rc && next.width <= w && next.height <= h)
        ciel_preview_put(fd, next.pixels, next.width, next.height);
    ciel_close(fd);
    if (rc) {
        free(next.pixels);
        return rc == CIEL_ERR_NO_MEMORY ? ciel_strerror(rc) : "Invalid or unsupported image";
    }
    strlcpy(next.path, path, sizeof(next.path));
    free(picture->pixels);
    *picture = next;
    return NULL;
}

static bool image_name(const char *name)
{
    const char *ext = strrchr(name, '.');
    if (!ext || strlen(ext) > 5)
        return false;
    char suffix[6];
    strlcpy(suffix, ext, sizeof(suffix));
    for (char *p = suffix; *p; p++)
        if (*p >= 'A' && *p <= 'Z')
            *p += 'a' - 'A';
    return !strcmp(suffix, ".bmp") || !strcmp(suffix, ".png") || !strcmp(suffix, ".jpg") ||
           !strcmp(suffix, ".jpeg") || !strcmp(suffix, ".webp");
}

const char *picture_step(picture_t *picture, bool forward)
{
    const char *current = picture_name(picture);
    char dir[CIEL_PATH_MAX];
    strlcpy(dir, picture->path, sizeof(dir));
    dir[current - picture->path] = 0;
    int fd = ciel_opendir(dir);
    if (fd < 0)
        return ciel_strerror(fd);

    /* Find both the nearest name and the wraparound name in one pass.
     * The memory cost is independent of the size of the folder. */
    ciel_dirent_t entry;
    char neighbor[sizeof(entry.name)] = {0}, wrap[sizeof(entry.name)] = {0};
    int rc;
    while ((rc = ciel_readdir(fd, &entry)) == 1) {
        if (entry.type != CIEL_DIRENT_FILE || !image_name(entry.name))
            continue;
        int order = strcmp(entry.name, current);
        if (!order)
            continue;
        char *best = (order > 0) == forward ? neighbor : wrap;
        if (!*best || (strcmp(entry.name, best) < 0) == forward)
            strlcpy(best, entry.name, sizeof(entry.name));
    }
    ciel_close(fd);
    if (rc < 0)
        return ciel_strerror(rc);
    if (!*neighbor && !*wrap)
        return "No other images in this folder";
    char path[CIEL_PATH_MAX];
    if (ciel_path_join(dir, *neighbor ? neighbor : wrap, path, sizeof(path)))
        return "Image path too long";
    return picture_open(picture, path);
}
