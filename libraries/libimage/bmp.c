#include <ciel/bmp.h>
#include <ciel/media.h>

#define BMP_MAX_WIDTH 4096u
#define BMP_MAX_HEIGHT 4096u

static uint16_t le16(const uint8_t *bytes)
{
    return (uint16_t)bytes[0] | ((uint16_t)bytes[1] << 8);
}

static uint32_t le32(const uint8_t *bytes)
{
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
           ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

static int exact(bmp_reader_t read, void *context,
                 uint8_t *bytes, unsigned length)
{
    while (length) {
        unsigned count = length > 1024 ? 1024 : length;
        int got = read(context, bytes, count);
        if (got <= 0 || (unsigned)got > count)
            return -1;
        bytes += got;
        length -= (unsigned)got;
    }
    return 0;
}

typedef struct {
    media_read_fn read;
    void *context;
    unsigned w, h, bpp, top_down;
} bitmap_t;

static int identify(const uint8_t *p, unsigned size)
{
    return size >= 54 && p[0] == 'B' && p[1] == 'M';
}

static int parse(media_read_fn read, void *context, bitmap_t *bmp)
{
    if (!read)
        return -1;
    uint8_t header[54];
    if (exact(read, context, header, sizeof(header)) < 0)
        return -1;
    unsigned w = le32(header + 18);
    unsigned raw_h = le32(header + 22);
    unsigned h = (raw_h & 0x80000000u) ? 0u - raw_h : raw_h;
    unsigned bpp = le16(header + 28);
    unsigned offset = le32(header + 10);
    if (header[0] != 'B' || header[1] != 'M' ||
        le32(header + 14) < 40 || le16(header + 26) != 1 ||
        le32(header + 30) != 0 || !w || w > BMP_MAX_WIDTH ||
        !h || h > BMP_MAX_HEIGHT ||
        (bpp != 24 && bpp != 32) || offset < sizeof(header) || offset > 4096)
        return -1;

    unsigned skip = offset - sizeof(header);
    while (skip) {
        unsigned count = skip > sizeof(header) ? sizeof(header) : skip;
        if (exact(read, context, header, count) < 0)
            return -1;
        skip -= count;
    }
    *bmp = (bitmap_t){read, context, w, h, bpp, raw_h >> 31};
    return 0;
}

static int decode(void *object, uint32_t *pixels, unsigned capacity)
{
    bitmap_t *bmp = object;
    unsigned w = bmp->w, h = bmp->h, bpp = bmp->bpp;
    if (!pixels || capacity < w * h)
        return -1;
    uint8_t row[1024];
    unsigned stride = (w * (bpp / 8) + 3) & ~3u;
    for (unsigned y = 0; y < h; y++) {
        unsigned dst = bmp->top_down ? y : h - 1 - y;
        for (unsigned x = 0; x < w;) {
            unsigned n = w - x > 256 ? 256 : w - x;
            unsigned bytes = x + n == w ? stride - x * (bpp / 8) : n * (bpp / 8);
            if (exact(bmp->read, bmp->context, row, bytes) < 0)
                return -1;
            for (unsigned i = 0; i < n; i++) {
                const uint8_t *pixel = row + i * (bpp / 8);
                pixels[dst * w + x++] = 0xff000000u | ((uint32_t)pixel[2] << 16) |
                                        ((uint32_t)pixel[1] << 8) | pixel[0];
            }
        }
    }
    return 0;
}

int bmp_decode(media_read_fn read, void *ctx, uint32_t *pixels,
                    unsigned capacity, unsigned *width, unsigned *height)
{
    bitmap_t bmp;
    if (!width || !height || parse(read, ctx, &bmp) || decode(&bmp, pixels, capacity))
        return -1;
    *width = bmp.w;
    *height = bmp.h;
    return 0;
}

static int open_bitmap(media_read_fn read, void *ctx, unsigned *w, unsigned *h, void **obj)
{
    static bitmap_t bmp;
    if (parse(read, ctx, &bmp))
        return -1;
    *w = bmp.w;
    *h = bmp.h;
    *obj = &bmp;
    return 0;
}

static void close_bitmap(void *obj) { *(bitmap_t *)obj = (bitmap_t){0}; }

const ciel_provider_t *ciel_image_codec_v1(void)
{
    static const ciel_image_codec_t table = {
        {1, sizeof(table), CIEL_DECODE, identify}, open_bitmap, decode, close_bitmap
    };
    return &table.base;
}
