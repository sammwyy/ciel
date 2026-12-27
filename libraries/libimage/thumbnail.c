#include <ciel/api.h>
#include <ciel/media.h>
#include "../../third_party/tjpgd/tjpgd.h"

typedef struct {
    ciel_input_t input;
    uint32_t *pixels;
    unsigned width, height, remaining, source_w, source_h;
} thumbnail_t;

static size_t pull(JDEC *jpg, uint8_t *dst, size_t count)
{
    thumbnail_t *t = jpg->device;
    uint8_t discard[128];
    unsigned done = 0;
    while (done < count && t->remaining) {
        unsigned n = count - done;
        if (!dst && n > sizeof(discard))
            n = sizeof(discard);
        if (n > t->remaining)
            n = t->remaining;
        int got = ciel_media_read(&t->input, dst ? dst + done : discard, n);
        if (got <= 0 || (unsigned)got > n)
            break;
        done += got;
        t->remaining -= got;
    }
    return done;
}

static int tile(JDEC *jpg, void *rgb, JRECT *rect)
{
    thumbnail_t *t = jpg->device;
    uint8_t *p = rgb;
    if (rect->right >= t->width || rect->bottom >= t->height)
        return 0;
    for (unsigned y = rect->top; y <= rect->bottom; y++)
        for (unsigned x = rect->left; x <= rect->right; x++, p += 3)
            t->pixels[y * t->width + x] = 0xff000000u | p[0] << 16 | p[1] << 8 | p[2];
    return 1;
}

/* Map MCU boundaries to disjoint destination rectangles. Even a 4K
 * source needs just the decoder workspace and the caller's small output. */
static int fit_tile(JDEC *jpg, void *rgb, JRECT *r)
{
    thumbnail_t *t = jpg->device;
    if (r->right >= t->source_w || r->bottom >= t->source_h)
        return 0;
    unsigned x0 = (r->left * t->width + t->source_w - 1) / t->source_w;
    unsigned y0 = (r->top * t->height + t->source_h - 1) / t->source_h;
    unsigned x1 = ((r->right + 1) * t->width + t->source_w - 1) / t->source_w;
    unsigned y1 = ((r->bottom + 1) * t->height + t->source_h - 1) / t->source_h;
    for (unsigned y = y0; y < y1; y++) {
        unsigned row = (y * t->source_h / t->height - r->top) * (r->right - r->left + 1);
        for (unsigned x = x0; x < x1; x++) {
            unsigned col = x * t->source_w / t->width - r->left;
            uint8_t *p = (uint8_t *)rgb + 3 * (row + col);
            t->pixels[y * t->width + x] = 0xff000000u | p[0] << 16 | p[1] << 8 | p[2];
        }
    }
    return 1;
}

static int read_file(void *ctx, void *dst, unsigned count)
{
    return ciel_read(*(int *)ctx, dst, count);
}

int ciel_image_fit(int fd, uint32_t *pixels, unsigned max_w, unsigned max_h,
                   unsigned *width, unsigned *height)
{
    if (!pixels || !width || !height || !max_w || !max_h || max_w > 4096 || max_h > 4096 ||
        ciel_seek(fd, 0))
        return -1;
    thumbnail_t t = {.input = {.read = read_file, .context = &fd}, .pixels = pixels,
                     .remaining = 8 * 1024 * 1024};
    JDEC jpg;
    uint32_t workspace[1536];
    if (read_file(&fd, t.input.prefix, 2) != 2)
        return -1;
    t.input.size = 2;
    if (memcmp(t.input.prefix, "\xff\xd8", 2) ||
        jd_prepare(&jpg, pull, workspace, sizeof(workspace), &t)) {
        if (ciel_seek(fd, 0) || ciel_image_decode(read_file, &fd, pixels, max_w * max_h, width, height))
            return -1;
        return *width <= max_w && *height <= max_h ? 0 : -1;
    }
    if (jpg.width > 4096 || jpg.height > 4096)
        return -1;
    t.width = jpg.width;
    t.height = jpg.height;
    if (t.width > max_w || t.height > max_h) {
        if (t.width * max_h > t.height * max_w) {
            t.height = t.height * max_w / t.width;
            t.width = max_w;
        } else {
            t.width = t.width * max_h / t.height;
            t.height = max_h;
        }
    }
    if (!t.width || !t.height)
        return -1;
    unsigned scale = 0;
    while (scale < 3 && ((unsigned)jpg.width >> (scale + 1)) >= t.width &&
           ((unsigned)jpg.height >> (scale + 1)) >= t.height)
        scale++;
    t.source_w = jpg.width >> scale;
    t.source_h = jpg.height >> scale;
    if (jd_decomp(&jpg, fit_tile, scale))
        return -1;
    *width = t.width;
    *height = t.height;
    return 0;
}

int ciel_image_thumbnail(media_read_fn read, void *ctx, uint32_t *pixels,
                         unsigned capacity, unsigned *width, unsigned *height)
{
    if (!read || !pixels || !width || !height)
        return -1;
    thumbnail_t t = {.input = {.read = read, .context = ctx}, .pixels = pixels,
                     .remaining = 2 * 1024 * 1024};
    while (t.input.size < 2) {
        int n = read(ctx, t.input.prefix + t.input.size, 2 - t.input.size);
        if (n <= 0 || (unsigned)n > 2 - t.input.size)
            return -1;
        t.input.size += n;
    }
    if (memcmp(t.input.prefix, "\xff\xd8", 2))
        return ciel_image_decode(ciel_media_read, &t.input, pixels, capacity, width, height);
    JDEC jpg;
    uint32_t workspace[1536];
    if (jd_prepare(&jpg, pull, workspace, sizeof(workspace), &t))
        return -1;
    for (unsigned scale = 0; scale <= 3; scale++) {
        t.width = jpg.width >> scale;
        t.height = jpg.height >> scale;
        if (!t.width || !t.height || t.width > 192 || t.height > 192 ||
            t.width > capacity / t.height)
            continue;
        if (jd_decomp(&jpg, tile, scale))
            return -1;
        *width = t.width;
        *height = t.height;
        return 0;
    }
    return -1;
}
