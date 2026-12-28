#include <deflate.h>
#include <png.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    ciel_png_read_fn read;
    void *ctx;
    uint32_t *pixels;
    unsigned width, height, color_type, bpp, out_w, out_h, y, dest_y;
    unsigned left, budget, crc, used, filter, pal_count;
    uint8_t *row, diagonal[4], type[4], transparent[3];
    uint8_t palette[256][4];
    int keyed;
} png_t;

static unsigned big(const uint8_t *p)
{
    return (unsigned)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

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

static int read_exact(png_t *p, uint8_t *dst, unsigned n)
{
    if (n > p->budget)
        return -1;
    p->budget -= n;
    while (n) {
        int got = p->read(p->ctx, dst, n);
        if (got <= 0 || (unsigned)got > n)
            return -1;
        dst += got;
        n -= got;
    }
    return 0;
}

static int begin(png_t *p)
{
    uint8_t header[8];
    if (read_exact(p, header, 8))
        return -1;
    p->left = big(header);
    memcpy(p->type, header + 4, 4);
    p->crc = ciel_crc32(0, p->type, 4);
    return p->left > p->budget;
}

static int piece(png_t *p, uint8_t *data, unsigned n)
{
    if (n > p->left || read_exact(p, data, n))
        return -1;
    p->crc = ciel_crc32(p->crc, data, n);
    p->left -= n;
    return 0;
}

static int finish(png_t *p)
{
    uint8_t crc[4];
    return p->left || read_exact(p, crc, 4) || big(crc) != p->crc;
}

static int skip(png_t *p)
{
    uint8_t buf[256];
    while (p->left)
        if (piece(p, buf, p->left < sizeof(buf) ? p->left : sizeof(buf)))
            return -1;
    return finish(p);
}

/* Expose consecutive IDAT chunks as one zlib stream. Leave the next
 * chunk header pending for the caller to validate through IEND. */
static int idat(void *ctx, void *data, unsigned n)
{
    png_t *p = ctx;
    while (!memcmp(p->type, "IDAT", 4)) {
        if (p->left) {
            if (n > p->left)
                n = p->left;
            return piece(p, data, n) ? -1 : (int)n;
        }
        if (finish(p) || begin(p))
            return -1;
    }
    return 0;
}

static unsigned paeth(int a, int b, int c)
{
    int x = abs(b - c), y = abs(a - c), z = abs(a + b - 2 * c);
    return x <= y && x <= z ? a : y <= z ? b : c;
}

static uint32_t expand_pixel(const png_t *p, const uint8_t *s)
{
    unsigned r, g, b, a = 255;
    switch (p->color_type) {
    case 0:
        r = g = b = s[0];
        if (p->keyed && s[0] == p->transparent[0])
            a = 0;
        break;
    case 2:
        r = s[0]; g = s[1]; b = s[2];
        if (p->keyed && !memcmp(s, p->transparent, 3))
            a = 0;
        break;
    case 3: {
        const uint8_t *e = s[0] < p->pal_count ? p->palette[s[0]] : p->palette[0];
        r = e[0]; g = e[1]; b = e[2]; a = e[3];
        break;
    }
    case 4:
        r = g = b = s[0];
        a = s[1];
        break;
    default:
        r = s[0]; g = s[1]; b = s[2]; a = s[3];
        break;
    }
    return a << 24 | r << 16 | g << 8 | b;
}

static void sample(png_t *p)
{
    if (p->dest_y == p->out_h || p->dest_y * p->height / p->out_h != p->y)
        return;
    uint32_t *dst = p->pixels + p->dest_y++ * p->out_w;
    for (unsigned x = 0; x < p->out_w; x++)
        dst[x] = expand_pixel(p, p->row + (x * p->width / p->out_w) * p->bpp);
}

static int rows(void *ctx, const void *data, unsigned size)
{
    png_t *p = ctx;
    const uint8_t *bytes = data;
    while (size--) {
        if (!p->used) {
            if (*bytes > 4 || p->y == p->height)
                return -1;
            p->filter = *bytes++;
            p->used = 1;
            continue;
        }
        /* Overwrite the previous row in place, preserving only the
         * upper-left predictor for each channel. */
        unsigned i = p->used - 1, channel = i % p->bpp;
        unsigned left = i < p->bpp ? 0 : p->row[i - p->bpp];
        unsigned above = p->row[i], corner = i < p->bpp ? 0 : p->diagonal[channel];
        p->diagonal[channel] = above;
        unsigned predict = p->filter == 4 ? paeth(left, above, corner) :
                           p->filter == 3 ? (left + above) / 2 :
                           p->filter == 2 ? above : p->filter == 1 ? left : 0;
        p->row[i] = *bytes++ + predict;
        if (p->used++ == p->width * p->bpp) {
            sample(p);
            p->y++;
            p->used = 0;
        }
    }
    return 0;
}

static int png_run(ciel_png_read_fn read, void *ctx, uint32_t *pixels, unsigned capacity,
                   unsigned max_w, unsigned max_h, int exact, unsigned *width,
                   unsigned *height, unsigned budget)
{
    if (!read || !pixels || !capacity || !width || !height || !max_w || !max_h ||
        max_w > 4096 || max_h > 4096 || !budget)
        return -1;
    png_t p = {.read = read, .ctx = ctx, .pixels = pixels, .budget = budget};
    uint8_t h[13];
    if (read_exact(&p, h, 8) || memcmp(h, "\x89PNG\r\n\x1a\n", 8) ||
        begin(&p) || memcmp(p.type, "IHDR", 4) || piece(&p, h, 13) || finish(&p))
        return -1;
    p.width = big(h);
    p.height = big(h + 4);
    p.color_type = h[9];
    p.bpp = p.color_type == 0 || p.color_type == 3 ? 1 :
            p.color_type == 4 ? 2 : p.color_type == 2 ? 3 : p.color_type == 6 ? 4 : 0;
    if (!p.width || !p.height || p.width > 4096 || p.height > 4096 ||
        h[8] != 8 || !p.bpp || h[10] || h[11] || h[12])
        return -1;
    if (exact) {
        if (p.width > capacity / p.height)
            return -1;
        p.out_w = p.width;
        p.out_h = p.height;
    } else {
        fit_bounds(p.width, p.height, max_w, max_h, capacity, &p.out_w, &p.out_h);
    }
    for (;;) {
        if (begin(&p))
            return -1;
        if (!memcmp(p.type, "IDAT", 4))
            break;
        if (!memcmp(p.type, "PLTE", 4)) {
            if (p.pal_count || p.keyed || !p.left || p.left % 3 || p.left > 768)
                return -1;
            p.pal_count = p.left / 3;
            for (unsigned i = 0; i < p.pal_count; i++) {
                if (piece(&p, p.palette[i], 3))
                    return -1;
                p.palette[i][3] = 255;
            }
            if (finish(&p))
                return -1;
        } else if (!memcmp(p.type, "tRNS", 4)) {
            if (p.keyed)
                return -1;
            if (p.color_type == 0) {
                if (p.left != 2 || piece(&p, h, 2) || finish(&p) || h[0])
                    return -1;
                p.transparent[0] = h[1];
            } else if (p.color_type == 2) {
                if (p.left != 6 || piece(&p, h, 6) || finish(&p) || h[0] || h[2] || h[4])
                    return -1;
                for (unsigned i = 0; i < 3; i++)
                    p.transparent[i] = h[2 * i + 1];
            } else if (p.color_type == 3) {
                if (!p.pal_count || !p.left || p.left > p.pal_count)
                    return -1;
                unsigned n = p.left;
                for (unsigned i = 0; i < n; i++)
                    if (piece(&p, &p.palette[i][3], 1))
                        return -1;
                if (finish(&p))
                    return -1;
            } else {
                return -1;
            }
            p.keyed = 1;
        } else if (!(p.type[0] & 32) || skip(&p)) {
            return -1;
        }
    }
    if (p.color_type == 3 && !p.pal_count)
        return -1;
    p.row = calloc(p.width, p.bpp);
    if (!p.row)
        return -1;
    int rc = ciel_inflate((ciel_filter_t){&p, idat, rows}, CIEL_ZLIB,
                          (1 + p.width * p.bpp) * p.height);
    free(p.row);
    if (rc || p.y != p.height || p.dest_y != p.out_h)
        return -1;
    while (p.type[0] & 32)
        if (!memcmp(p.type, "tRNS", 4) || skip(&p) || begin(&p))
            return -1;
    if (memcmp(p.type, "IEND", 4) || finish(&p))
        return -1;
    *width = p.out_w;
    *height = p.out_h;
    return 0;
}

int ciel_png_fit(ciel_png_read_fn read, void *context, uint32_t *pixels,
                 unsigned capacity, unsigned max_width, unsigned max_height,
                 unsigned *width, unsigned *height, unsigned budget)
{
    return png_run(read, context, pixels, capacity, max_width, max_height, 0,
                   width, height, budget);
}

int ciel_png_decode(ciel_png_read_fn read, void *context, uint32_t *pixels,
                    unsigned capacity, unsigned *width, unsigned *height)
{
    return png_run(read, context, pixels, capacity, 4096, 4096, 1,
                   width, height, 8 * 1024 * 1024);
}
