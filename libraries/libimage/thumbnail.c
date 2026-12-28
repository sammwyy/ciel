#include <ciel/api.h>
#include <ciel/media.h>
#include "fit.h"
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

static int fit(media_read_fn read, void *ctx, uint32_t *pixels, unsigned capacity,
               unsigned max_w, unsigned max_h, unsigned *width, unsigned *height, unsigned budget)
{
    if (!read || !pixels || !capacity || !width || !height || !max_w || !max_h ||
        max_w > 4096 || max_h > 4096)
        return -1;
    thumbnail_t t = {.input = {.read = read, .context = ctx}, .pixels = pixels, .remaining = budget};
    uint8_t *prefix = t.input.prefix;
    while (t.input.size < 29) {
        unsigned want = 29 - t.input.size;
        int n = read(ctx, prefix + t.input.size, want);
        if (n < 0 || (unsigned)n > want)
            return -1;
        if (!n)
            break;
        t.input.size += n;
    }
    if (t.input.size == 29 && !memcmp(prefix, "\x89PNG\r\n\x1a\n", 8) &&
        prefix[24] == 8 && (prefix[25] == 2 || prefix[25] == 6) && !prefix[28])
        return image_png_fit(&t.input, budget, pixels, capacity, max_w, max_h, width, height);
    if (t.input.size < 2 || memcmp(prefix, "\xff\xd8", 2)) {
        if (ciel_image_decode(ciel_media_read, &t.input, pixels, capacity, width, height))
            return -1;
        return *width <= max_w && *height <= max_h ? 0 : -1;
    }
    JDEC jpg;
    uint32_t workspace[1536];
    if (jd_prepare(&jpg, pull, workspace, sizeof(workspace), &t) ||
        !jpg.width || !jpg.height || jpg.width > 4096 || jpg.height > 4096)
        return -1;
    image_bounds(jpg.width, jpg.height, max_w, max_h, capacity, &t.width, &t.height);
    /* Keep full-resolution chroma reconstruction when no scaling is
     * necessary and a seekable input can retry the lightweight decoder. */
    if (read == read_file && t.width == jpg.width && t.height == jpg.height &&
        t.width <= 320 && t.height <= 192) {
        int fd = *(int *)ctx;
        if (!ciel_seek(fd, 0) && !ciel_image_decode(read_file, ctx, pixels, capacity, width, height))
            return 0;
        t.input.size = t.input.pos = 0;
        t.remaining = budget;
        if (ciel_seek(fd, 0) || jd_prepare(&jpg, pull, workspace, sizeof(workspace), &t) ||
            jpg.width != t.width || jpg.height != t.height)
            return -1;
    }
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

int ciel_image_fit_stream(media_read_fn read, void *ctx, uint32_t *pixels, unsigned max_w,
                          unsigned max_h, unsigned *width, unsigned *height)
{
    return fit(read, ctx, pixels, max_w * max_h, max_w, max_h, width, height, 8 * 1024 * 1024);
}

int ciel_image_fit(int fd, uint32_t *pixels, unsigned max_w, unsigned max_h,
                   unsigned *width, unsigned *height)
{
    if (!pixels || !width || !height || !max_w || !max_h || max_w > 4096 || max_h > 4096 ||
        ciel_seek(fd, 0))
        return -1;
    if (!ciel_image_fit_stream(read_file, &fd, pixels, max_w, max_h, width, height))
        return 0;
    /* Only retry unsupported progressive JPEGs with the seekable provider. */
    uint8_t sig[2];
    if (ciel_seek(fd, 0) || read_file(&fd, sig, 2) != 2 || memcmp(sig, "\xff\xd8", 2) ||
        ciel_seek(fd, 0) || ciel_image_decode(read_file, &fd, pixels, max_w*max_h, width, height))
        return -1;
    return *width <= max_w && *height <= max_h ? 0 : -1;
}

int ciel_image_thumbnail(media_read_fn read, void *ctx, uint32_t *pixels,
                         unsigned capacity, unsigned *width, unsigned *height)
{
    return fit(read, ctx, pixels, capacity, 192, 192, width, height, 2 * 1024 * 1024);
}
