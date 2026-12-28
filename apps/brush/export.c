#include "export.h"
#include <deflate.h>
#include <string.h>

typedef struct {
    image_t im;
    write_fn write;
    void *ctx;
    int x, y;
} encoder_t;

static void big(uint8_t *out, unsigned v)
{
    for (int i = 0; i < 4; i++)
        out[3 - i] = v >> (8 * i);
}

static int chunk(encoder_t *e, const char *name, const void *data, unsigned n)
{
    uint8_t header[8], tail[4];
    big(header, n);
    memcpy(header + 4, name, 4);
    big(tail, deflate_crc32(deflate_crc32(0, name, 4), data, n));
    return e->write(e->ctx, header, 8) || (n && e->write(e->ctx, data, n)) || e->write(e->ctx, tail, 4);
}

static int png_read(void *ctx, void *buf, unsigned n)
{
    encoder_t *e = ctx;
    uint8_t *out = buf;
    unsigned i = 0;
    while (i < n && e->y < e->im.h) {
        if (!e->x)
            out[i++] = 0; /* filter: none */
        while (i + 4 <= n && e->x < e->im.w) {
            uint32_t c = e->im.pixels[e->y * e->im.w + e->x++];
            out[i++] = c >> 16;
            out[i++] = c >> 8;
            out[i++] = c;
            out[i++] = c >> 24;
        }
        if (e->x < e->im.w)
            break;
        e->x = 0;
        e->y++;
        if (i + 5 > n)
            break;
    }
    return i;
}

static int png_write(void *ctx, const void *buf, unsigned n)
{
    return chunk(ctx, "IDAT", buf, n);
}

static int png(encoder_t *e)
{
    uint8_t header[13] = {[8] = 8, [9] = 6};
    big(header, e->im.w);
    big(header + 4, e->im.h);
    return e->write(e->ctx, "\x89PNG\r\n\x1a\n", 8) || chunk(e, "IHDR", header, 13) ||
           deflate_encode((codec_stream_t){e, png_read, png_write}, DEFLATE_ZLIB) ||
           chunk(e, "IEND", NULL, 0);
}

static void little(uint8_t *out, unsigned v)
{
    for (int i = 0; i < 4; i++)
        out[i] = v >> (8 * i);
}

static int bmp(encoder_t *e)
{
    image_t im = e->im;
    uint8_t header[54] = {'B', 'M', [10] = 54, [14] = 40, [26] = 1, [28] = 24};
    unsigned stride = (im.w * 3 + 3) & ~3u;
    little(header + 2, 54 + stride * im.h);
    little(header + 18, im.w);
    little(header + 22, im.h);
    little(header + 34, stride * im.h);
    if (e->write(e->ctx, header, sizeof(header)))
        return -1;
    uint8_t buf[768];
    for (int y = im.h - 1; y >= 0; y--)
        for (int x = 0; x < im.w; x += 256) {
            int n = min(im.w - x, 256);
            for (int i = 0; i < n; i++) {
                uint32_t v = over(0xffffffff, im.pixels[y * im.w + x + i]);
                buf[3 * i] = v;
                buf[3 * i + 1] = v >> 8;
                buf[3 * i + 2] = v >> 16;
            }
            int size = (n * 3 + 3) & ~3;
            memset(buf + n * 3, 0, size - n * 3);
            if (e->write(e->ctx, buf, size))
                return -1;
        }
    return 0;
}

typedef struct {
    encoder_t *output;
    unsigned count, pending, length;
    uint8_t data[1024];
    int error;
} bits_t;

static void put(bits_t *b, unsigned v, unsigned n)
{
    b->pending |= v << b->count;
    b->count += n;
    while (b->count >= 8) {
        b->data[b->length++ % sizeof(b->data)] = b->pending;
        b->pending >>= 8;
        b->count -= 8;
        if (b->output && !(b->length % sizeof(b->data)) && !b->error)
            b->error = b->output->write(b->output->ctx, b->data, sizeof(b->data));
    }
}

/* VP8L writes canonical Huffman codes MSB first inside an LSB bitstream.
 * Green also carries 24 length codes: 232 short and 48 long leaves. */
static void symbol(bits_t *b, unsigned v, bool green)
{
    bool long_code = green && v >= 232;
    if (long_code)
        v += 232;
    v = ((v & 0x5555) << 1) | ((v & 0xaaaa) >> 1);
    v = ((v & 0x3333) << 2) | ((v & 0xcccc) >> 2);
    v = ((v & 0x0f0f) << 4) | ((v & 0xf0f0) >> 4);
    put(b, long_code ? ((v & 255) << 1) | (v >> 15) : v, 8 + long_code);
}

static void codebook(bits_t *b, bool green)
{
    put(b, 0, 1);
    put(b, 9, 4);
    /* The only code lengths in use are 8 and 9. */
    for (int i = 0; i < 11; i++)
        put(b, 0, 3);
    put(b, 1, 3);
    put(b, 1, 3);
    put(b, 0, 1);
    for (int i = 0; i < (green ? 280 : 256); i++)
        put(b, green && i >= 232, 1);
}

/* Flat paint strokes compress as runs copied from the previous pixel.
 * A counting pass provides RIFF sizes without buffering the whole file. */
static int lossless(image_t im, encoder_t *out)
{
    bits_t b = {.output = out};
    put(&b, 0x2f, 8);
    put(&b, im.w - 1, 14);
    put(&b, im.h - 1, 14);
    put(&b, 1, 4);
    put(&b, 0, 3); /* no transforms, cache or spatial code groups */
    for (int i = 0; i < 4; i++)
        codebook(&b, i == 0);
    put(&b, 9, 4); /* singleton distance alphabet: one pixel to the left */
    for (int i = 0, total = im.w * im.h; i < total && !b.error;) {
        uint32_t color = im.pixels[i++];
        symbol(&b, (color >> 8) & 255, true);
        symbol(&b, (color >> 16) & 255, false);
        symbol(&b, color & 255, false);
        symbol(&b, color >> 24, false);
        int start = i;
        while (i < total && i - start < 4096 && im.pixels[i] == color)
            i++;
        if (i > start) {
            unsigned length = i - start - 1, extra = 0;
            while ((length >> extra) > 3)
                extra++;
            symbol(&b, 256 + 2 * extra + (length >> extra), true);
            put(&b, length & ((1u << extra) - 1), extra);
        }
    }
    if (b.count)
        put(&b, 0, 8 - b.count);
    unsigned rest = b.length % sizeof(b.data);
    if (b.error || (out && rest && out->write(out->ctx, b.data, rest)))
        return -1;
    return b.length;
}

static int webp(encoder_t *e)
{
    uint8_t header[20] = "RIFF....WEBPVP8L";
    int size = lossless(e->im, NULL);
    if (size < 0)
        return -1;
    little(header + 4, 12 + size + (size & 1));
    little(header + 16, size);
    return e->write(e->ctx, header, sizeof(header)) || lossless(e->im, e) != size ||
           ((size & 1) && e->write(e->ctx, "", 1));
}

int encode(image_t image, enum format fmt, write_fn write, void *context)
{
    encoder_t encoder = {image, write, context, 0, 0};
    switch (fmt) {
    case PNG: return png(&encoder);
    case BMP: return bmp(&encoder);
    case WEBP: return webp(&encoder);
    default: return -1;
    }
}
