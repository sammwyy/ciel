#include <jpeg.h>
#include "../../third_party/tjpgd/tjpgd.h"

typedef struct {
    ciel_jpeg_read_fn read;
    void *ctx;
    uint32_t *pixels;
    unsigned width, height, remaining, source_w, source_h;
} jpeg_t;

static void fit_bounds(unsigned w, unsigned h, unsigned max_w, unsigned max_h,
                       unsigned capacity, unsigned *width, unsigned *height)
{
    unsigned x = w, y = h;
    if (x > max_w || y > max_h) {
        if (w * max_h > h * max_w) {
            x = max_w;
            y = h * max_w / w;
        } else {
            x = w * max_h / h;
            y = max_h;
        }
    }
    if (!x) x = 1;
    if (!y) y = 1;
    while (x * y > capacity) {
        x = (x + 1) / 2;
        y = (y + 1) / 2;
    }
    *width = x;
    *height = y;
}

static size_t pull(JDEC *jpg, uint8_t *dst, size_t count)
{
    jpeg_t *j = jpg->device;
    uint8_t discard[128];
    unsigned done = 0;
    while (done < count && j->remaining) {
        unsigned n = count - done;
        if (!dst && n > sizeof(discard))
            n = sizeof(discard);
        if (n > j->remaining)
            n = j->remaining;
        int got = j->read(j->ctx, dst ? dst + done : discard, n);
        if (got <= 0 || (unsigned)got > n)
            break;
        done += got;
        j->remaining -= got;
    }
    return done;
}

/* Map MCU boundaries to disjoint destination rectangles. Even a 4K
 * source needs just the decoder workspace and the caller's small output. */
static int fit_tile(JDEC *jpg, void *rgb, JRECT *r)
{
    jpeg_t *j = jpg->device;
    if (r->right >= j->source_w || r->bottom >= j->source_h)
        return 0;
    unsigned x0 = (r->left * j->width + j->source_w - 1) / j->source_w;
    unsigned y0 = (r->top * j->height + j->source_h - 1) / j->source_h;
    unsigned x1 = ((r->right + 1) * j->width + j->source_w - 1) / j->source_w;
    unsigned y1 = ((r->bottom + 1) * j->height + j->source_h - 1) / j->source_h;
    for (unsigned y = y0; y < y1; y++) {
        unsigned row = (y * j->source_h / j->height - r->top) * (r->right - r->left + 1);
        for (unsigned x = x0; x < x1; x++) {
            unsigned col = x * j->source_w / j->width - r->left;
            uint8_t *p = (uint8_t *)rgb + 3 * (row + col);
            j->pixels[y * j->width + x] = 0xff000000u | p[0] << 16 | p[1] << 8 | p[2];
        }
    }
    return 1;
}

int ciel_jpeg_probe(ciel_jpeg_read_fn read, void *context,
                    unsigned *width, unsigned *height, unsigned budget)
{
    if (!read || !width || !height || !budget)
        return -1;
    jpeg_t j = {.read = read, .ctx = context, .remaining = budget};
    JDEC jpg;
    uint32_t workspace[1536];
    if (jd_prepare(&jpg, pull, workspace, sizeof(workspace), &j) ||
        !jpg.width || !jpg.height || jpg.width > 4096 || jpg.height > 4096)
        return -1;
    *width = jpg.width;
    *height = jpg.height;
    return 0;
}

static int jpeg_run(ciel_jpeg_read_fn read, void *ctx, uint32_t *pixels, unsigned capacity,
                    unsigned max_w, unsigned max_h, int exact, unsigned *width,
                    unsigned *height, unsigned budget)
{
    if (!read || !pixels || !capacity || !width || !height || !max_w || !max_h ||
        max_w > 4096 || max_h > 4096 || !budget)
        return -1;
    jpeg_t j = {.read = read, .ctx = ctx, .pixels = pixels, .remaining = budget};
    JDEC jpg;
    uint32_t workspace[1536];
    if (jd_prepare(&jpg, pull, workspace, sizeof(workspace), &j) ||
        !jpg.width || !jpg.height || jpg.width > 4096 || jpg.height > 4096)
        return -1;
    if (exact) {
        if (jpg.width > capacity / jpg.height)
            return -1;
        j.width = jpg.width;
        j.height = jpg.height;
    } else {
        fit_bounds(jpg.width, jpg.height, max_w, max_h, capacity, &j.width, &j.height);
    }
    unsigned scale = 0;
    while (scale < 3 && ((unsigned)jpg.width >> (scale + 1)) >= j.width &&
           ((unsigned)jpg.height >> (scale + 1)) >= j.height)
        scale++;
    j.source_w = jpg.width >> scale;
    j.source_h = jpg.height >> scale;
    if (jd_decomp(&jpg, fit_tile, scale))
        return -1;
    *width = j.width;
    *height = j.height;
    return 0;
}

int ciel_jpeg_fit(ciel_jpeg_read_fn read, void *context, uint32_t *pixels,
                  unsigned capacity, unsigned max_width, unsigned max_height,
                  unsigned *width, unsigned *height, unsigned budget)
{
    return jpeg_run(read, context, pixels, capacity, max_width, max_height, 0,
                    width, height, budget);
}

int ciel_jpeg_decode(ciel_jpeg_read_fn read, void *context, uint32_t *pixels,
                     unsigned capacity, unsigned *width, unsigned *height)
{
    return jpeg_run(read, context, pixels, capacity, 4096, 4096, 1,
                    width, height, 8 * 1024 * 1024);
}
