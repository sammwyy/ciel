#include <ciel/heap.h>
#include <ciel/media.h>
#include <ciel/string.h>
#ifdef WEBP
#define SIMPLEWEBP_CIEL
#define SIMPLEWEBP_DISABLE_STDIO
#include "../../third_party/simplewebp/simplewebp.h"
static simplewebp *image;
#else
#define STBI_NO_STDIO
#include "../../third_party/stb/stb_image.h"
#endif

static uint8_t input[128 * 1024];
static unsigned length, width, height;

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
    scratch_reset();
    length = 0;
    while (length < sizeof(input)) {
        unsigned want = sizeof(input) - length;
        int n = read(ctx, input + length, want);
        if (n < 0 || (unsigned)n > want)
            return -1;
        if (!n)
            break;
        length += n;
    }
    if (length == sizeof(input))
        return -1;
#ifdef WEBP
    if (simplewebp_load_from_memory(input, length, NULL, &image))
        return -1;
    simplewebp_get_dimensions(image, &width, &height);
#else
    int x, y, channels;
    if (!stbi_info_from_memory(input, length, &x, &y, &channels))
        return -1;
    width = x;
    height = y;
    scratch_reset();
#endif
    *w = width;
    *h = height;
    *obj = input;
    return 0;
}

static int decode(void *obj, uint32_t *pixels, unsigned capacity)
{
    if (obj != input || !width || !height || width > 320 || height > 192 ||
        capacity < width * height)
        return -1;
#ifdef WEBP
    uint8_t *rgba = (uint8_t *)pixels;
    if (simplewebp_decode(image, rgba, NULL))
        return -1;
#else
    int x, y, channels;
    uint8_t *rgba = stbi_load_from_memory(input, length, &x, &y, &channels, 4);
    if (!rgba || (unsigned)x != width || (unsigned)y != height)
        return -1;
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
#endif
    scratch_reset();
}

const ciel_provider_t *ciel_image_codec_v1(void)
{
    static const ciel_image_codec_t table = {
        {1, sizeof(table), CIEL_DECODE, identify}, open_image, decode, close_image
    };
    return &table.base;
}
