#include <ciel/media.h>
#include "../../third_party/tjpgd/tjpgd.h"

typedef struct {
    ciel_input_t input;
    uint32_t *pixels;
    unsigned width, height, remaining;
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
