#include <ciel/media.h>
#include <ciel/string.h>
#ifdef WEBP
#include <stdlib.h>
#include <webp.h>
#define SIMPLEWEBP_DISABLE_STDIO
#include "../../third_party/simplewebp/simplewebp.h"
static simplewebp *image;
/* simplewebp requires random access to the compressed container. */
static uint8_t *input;
#else
#include <ciel/heap.h>
#define STBI_NO_STDIO
#include "../../third_party/stb/stb_image.h"

typedef struct {
    media_read_fn read;
    void *context;
    unsigned consumed;
    int eof, failed;
} stream_t;

static uint8_t *decoded;

static int read_chunk(void *ctx, char *dst, int count)
{
    stream_t *s = ctx;
    int total = 0;
    while (!s->eof && total < count) {
        unsigned want = count - total;
        if (want > 1024)
            want = 1024;
        if (want > 128 * 1024 - s->consumed)
            want = 128 * 1024 - s->consumed;
        int n = want ? s->read(s->context, dst + total, want) : -1;
        if (n <= 0 || (unsigned)n > want) {
            s->eof = 1;
            s->failed = n != 0;
            break;
        }
        s->consumed += n;
        total += n;
    }
    return total;
}

static void skip_chunk(void *ctx, int count)
{
    stream_t *s = ctx;
    char discard[128];
    while (count > 0) {
        int want = count > 128 ? 128 : count;
        if (read_chunk(s, discard, want) != want)
            break;
        count -= want;
    }
    if (count)
        s->failed = s->eof = 1;
}

static int at_end(void *ctx) { return ((stream_t *)ctx)->eof; }
#endif

static unsigned width, height;

static int identify(const uint8_t *p, unsigned n)
{
#ifdef WEBP
    return n >= 12 && !memcmp(p, "RIFF", 4) && !memcmp(p + 8, "WEBP", 4);
#else
    return n >= 8 && (!memcmp(p, "\x89PNG\r\n\x1a\n", 8) ||
                      !memcmp(p, "\xff\xd8\xff", 3));
#endif
}

static int open_image(media_read_fn read, void *ctx, unsigned *w, unsigned *h, void **obj)
{
#ifdef WEBP
    uint8_t header[12];
    unsigned length = 0;
    while (length < sizeof(header)) {
        int n = read(ctx, header + length, sizeof(header) - length);
        if (n <= 0 || (unsigned)n > sizeof(header) - length)
            return -1;
        length += n;
    }
    uint32_t bytes;
    memcpy(&bytes, header + 4, sizeof(bytes));
    if (!identify(header, length) || bytes < 4 || bytes > 8 * 1024 * 1024 - 8)
        return -1;
    bytes += 8;
    input = malloc(bytes);
    if (!input)
        return -1;
    memcpy(input, header, length);
    while (length < bytes) {
        unsigned want = bytes - length < 4096 ? bytes - length : 4096;
        int n = read(ctx, input + length, want);
        if (n <= 0 || (unsigned)n > want)
            break;
        length += n;
    }
    if (length != bytes || simplewebp_load_from_memory(input, length, NULL, &image)) {
        free(input);
        input = NULL;
        return -1;
    }
    simplewebp_get_dimensions(image, &width, &height);
    *obj = image;
#else
    scratch_reset();
    stream_t stream = { .read = read, .context = ctx };
    const stbi_io_callbacks callbacks = { read_chunk, skip_chunk, at_end };
    int x, y, channels;
    decoded = stbi_load_from_callbacks(&callbacks, &stream, &x, &y, &channels, 4);
    if (!decoded || stream.failed)
        return -1;
    width = x;
    height = y;
    *obj = decoded;
#endif
    *w = width;
    *h = height;
    return 0;
}

static int decode(void *obj, uint32_t *pixels, unsigned capacity)
{
    if (!obj || !width || !height || width > 4096 || height > 4096 ||
        capacity < width * height)
        return -1;
#ifdef WEBP
    uint8_t *rgba = (uint8_t *)pixels;
    if (simplewebp_decode(image, rgba, NULL))
        return -1;
#else
    uint8_t *rgba = obj;
#endif
    for (unsigned i = 0; i < width * height; i++, rgba += 4)
        pixels[i] = (uint32_t)rgba[3] << 24 | rgba[0] << 16 | rgba[1] << 8 | rgba[2];
    return 0;
}

static void close_image(void *obj)
{
    (void)obj;
#ifdef WEBP
    simplewebp_unload(image);
    free(input);
    input = NULL;
#else
    scratch_reset();
#endif
}

#ifdef WEBP
int webp_decode(webp_reader_t read, void *ctx, uint32_t *pixels,
                     unsigned capacity, unsigned *w, unsigned *h)
{
    void *obj = NULL;
    if (!read || !pixels || !w || !h || open_image(read, ctx, w, h, &obj))
        return -1;
    int rc = decode(obj, pixels, capacity);
    close_image(obj);
    return rc;
}
#endif

const ciel_provider_t *ciel_image_codec_v1(void)
{
    static const ciel_image_codec_t table = {
        {1, sizeof(table), CIEL_DECODE, identify}, open_image, decode, close_image
    };
    return &table.base;
}
