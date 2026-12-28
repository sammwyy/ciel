#include <ciel/deflate.h>
#include <ciel/string.h>
#include <stdlib.h>
#include "fit.h"

typedef struct {
    ciel_input_t *input;
    uint32_t *pixels;
    unsigned width, height, channels, out_w, out_h, y, dest_y;
    unsigned left, budget, crc, used, filter;
    uint8_t *row, diagonal[4], type[4], transparent[3];
    int keyed;
} png_t;

static unsigned big(const uint8_t *p)
{
    return (unsigned)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

static int read_exact(png_t *p, uint8_t *dst, unsigned n)
{
    if (n > p->budget)
        return -1;
    p->budget -= n;
    while (n) {
        int got = ciel_media_read(p->input, dst, n);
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
    memcpy(p->type, header+4, 4);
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
    int x = abs(b-c), y = abs(a-c), z = abs(a+b-2*c);
    return x <= y && x <= z ? a : y <= z ? b : c;
}

static void sample(png_t *p)
{
    if (p->dest_y == p->out_h || p->dest_y * p->height / p->out_h != p->y)
        return;
    uint32_t *dst = p->pixels + p->dest_y++ * p->out_w;
    for (unsigned x = 0; x < p->out_w; x++) {
        uint8_t *s = p->row + (x * p->width / p->out_w) * p->channels;
        unsigned alpha = p->channels == 4 ? s[3] :
                         p->keyed && !memcmp(s, p->transparent, 3) ? 0 : 255;
        dst[x] = alpha << 24 | s[0] << 16 | s[1] << 8 | s[2];
    }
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
        unsigned i = p->used - 1, channel = i % p->channels;
        unsigned left = i < p->channels ? 0 : p->row[i-p->channels];
        unsigned above = p->row[i], corner = i < p->channels ? 0 : p->diagonal[channel];
        p->diagonal[channel] = above;
        unsigned predict = p->filter == 4 ? paeth(left, above, corner) :
                           p->filter == 3 ? (left + above) / 2 :
                           p->filter == 2 ? above : p->filter == 1 ? left : 0;
        p->row[i] = *bytes++ + predict;
        if (p->used++ == p->width * p->channels) {
            sample(p);
            p->y++;
            p->used = 0;
        }
    }
    return 0;
}

int image_png_fit(ciel_input_t *source, unsigned budget, uint32_t *pixels, unsigned capacity,
                  unsigned max_w, unsigned max_h, unsigned *width, unsigned *height)
{
    png_t p = {.input = source, .pixels = pixels, .budget = budget};
    uint8_t h[13];
    if (read_exact(&p, h, 8) || memcmp(h, "\x89PNG\r\n\x1a\n", 8) ||
        begin(&p) || memcmp(p.type, "IHDR", 4) || piece(&p, h, 13) || finish(&p))
        return -1;
    p.width = big(h);
    p.height = big(h+4);
    if (!p.width || !p.height || p.width > 4096 || p.height > 4096 ||
        h[8] != 8 || (h[9] != 2 && h[9] != 6) || h[10] || h[11] || h[12])
        return -1;
    p.channels = h[9] == 2 ? 3 : 4;
    image_bounds(p.width, p.height, max_w, max_h, capacity, &p.out_w, &p.out_h);
    for (;;) {
        if (begin(&p))
            return -1;
        if (!memcmp(p.type, "IDAT", 4))
            break;
        if (!memcmp(p.type, "tRNS", 4)) {
            if (p.keyed || p.channels != 3 || piece(&p, h, 6) || finish(&p) || h[0] || h[2] || h[4])
                return -1;
            p.keyed = 1;
            for (unsigned i = 0; i < 3; i++)
                p.transparent[i] = h[2*i+1];
        } else if ((!(p.type[0] & 32) && memcmp(p.type, "PLTE", 4)) || skip(&p))
            return -1;
    }
    p.row = calloc(p.width, p.channels);
    if (!p.row)
        return -1;
    int rc = ciel_inflate((ciel_filter_t){&p, idat, rows}, CIEL_ZLIB,
                          (1 + p.width * p.channels) * p.height);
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
