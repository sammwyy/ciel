#include <ciel/api.h>
#include "internal.h"
#include <jpeg.h>
#include <stdlib.h>
#include <string.h>

static int read_image(void *context, void *dst, unsigned length)
{
    return ciel_read(*(int *)context, dst, length);
}

int ciel_image_preview(int fd, uint32_t *pixels, unsigned capacity, unsigned *width, unsigned *height)
{
    if (!pixels || !capacity || !width || !height)
        return CIEL_ERR_INVALID;
    if (!ciel_preview_get(fd, pixels, capacity, width, height))
        return 0;
    if (ciel_seek(fd, 0))
        return CIEL_ERR_IO;
    int result = ciel_image_thumbnail(read_image, &fd, pixels, capacity, width, height);
    /* A JPEG outside the reduced decoder's profile may still fit the
     * normal decoder (e.g. a small progressive JPEG). */
    uint8_t sig[2];
    if (result && !ciel_seek(fd, 0) && ciel_read(fd, sig, 2) == 2 &&
        sig[0] == 0xff && sig[1] == 0xd8 && !ciel_seek(fd, 0))
        result = ciel_image_decode(read_image, &fd, pixels, capacity, width, height);
    if (!result)
        ciel_preview_put(fd, pixels, *width, *height);
    return result;
}

static int fit_provider(const ciel_image_codec_t *codec, void *object, unsigned w, unsigned h,
                        uint32_t *pixels, unsigned capacity, unsigned *width, unsigned *height,
                        unsigned max_w, unsigned max_h, unsigned budget)
{
    if (w * h > budget / 4)
        return CIEL_ERR_NO_MEMORY;
    unsigned x = w, y = h;
    if (x > max_w || y > max_h) {
        if (w * max_h > h * max_w) {
            x = max_w;
            y = h * max_w / w;
        } else {
            y = max_h;
            x = w * max_h / h;
        }
        if (!x) x = 1;
        if (!y) y = 1;
    }
    while (x * y > capacity) {
        x = (x + 1) / 2;
        y = (y + 1) / 2;
    }
    uint32_t *src = malloc(w * h * sizeof(*src));
    if (!src)
        return CIEL_ERR_NO_MEMORY;
    int rc = codec->decode(object, src, w * h);
    if (!rc) {
        for (unsigned j = 0; j < y; j++)
            for (unsigned i = 0; i < x; i++)
                pixels[j * x + i] = src[(j * h / y) * w + i * w / x];
        *width = x;
        *height = y;
    }
    free(src);
    return rc;
}

int image_provider_decode(media_read_fn read, void *ctx, uint32_t **pixels, unsigned capacity,
                          unsigned *width, unsigned *height, unsigned max_w, unsigned max_h,
                          unsigned budget)
{
    ciel_input_t input = { .read = read, .context = ctx };
    int handle;
    const ciel_image_codec_t *codec = (const void *)ciel_media_find(CIEL_IMAGE, &input, &handle);
    if (!codec)
        return CIEL_ERR_UNSUPPORTED;
    void *object = 0;
    int result = CIEL_ERR_CORRUPT;
    unsigned w, h;
    if (codec->open && codec->decode && codec->close &&
        !codec->open(ciel_media_read, &input, &w, &h, &object)) {
        if (w && h && w <= 4096 && h <= 4096) {
            if (!*pixels && w * h > capacity) {
                result = CIEL_ERR_MESSAGE_SIZE;
            } else if (!*pixels) {
                capacity = w * h;
                *pixels = malloc(capacity * sizeof(uint32_t));
                if (!*pixels)
                    result = CIEL_ERR_NO_MEMORY;
            }
            if (*pixels && budget && (w > max_w || h > max_h || w * h > capacity))
                result = fit_provider(codec, object, w, h, *pixels, capacity, width, height,
                                      max_w, max_h, budget);
            else if (*pixels && w <= capacity / h && !codec->decode(object, *pixels, capacity)) {
                *width = w;
                *height = h;
                result = 0;
            }
        }
        codec->close(object);
    }
    ciel_dlclose(handle);
    return result;
}

int ciel_image_decode(media_read_fn read, void *ctx, uint32_t *pixels,
                      unsigned capacity, unsigned *width, unsigned *height)
{
    if (!pixels || !width || !height)
        return -1;
    return image_provider_decode(read, ctx, &pixels, capacity, width, height, 0, 0, 0) ? -1 : 0;
}

static unsigned big(const uint8_t *p)
{
    return (unsigned)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

int ciel_image_load(int fd, uint32_t **pixels, unsigned *width, unsigned *height)
{
    return ciel_image_load_limit(fd, pixels, width, height, 4096 * 4096);
}

int ciel_image_load_limit(int fd, uint32_t **pixels, unsigned *width, unsigned *height,
                          unsigned max_pixels)
{
    if (!pixels || !width || !height)
        return CIEL_ERR_INVALID;
    uint8_t sig[24];
    if (ciel_seek(fd, 0) || ciel_read(fd, sig, sizeof(sig)) != sizeof(sig) || ciel_seek(fd, 0))
        return CIEL_ERR_IO;
    /* Prefer the row/MCU decoders. Check dimensions again so editing a
     * file never replaces it with a reduced preview. */
    unsigned w = 0, h = 0;
    if (!memcmp(sig, "\x89PNG\r\n\x1a\n", 8)) {
        w = big(sig + 16);
        h = big(sig + 20);
    } else if (sig[0] == 255 && sig[1] == 216) {
        if (jpeg_probe(read_image, &fd, &w, &h, 8 * 1024 * 1024))
            w = h = 0;
        if (ciel_seek(fd, 0))
            return CIEL_ERR_IO;
    }
    uint32_t *out = NULL;
    int rc;
    if (w && h) {
        if (w > 4096 || h > 4096)
            return CIEL_ERR_UNSUPPORTED;
        if (w * h > max_pixels)
            return CIEL_ERR_MESSAGE_SIZE;
        out = malloc(w * h * sizeof(*out));
        if (!out)
            return CIEL_ERR_NO_MEMORY;
        rc = ciel_image_fit(fd, out, w, h, width, height) ||
             w != *width || h != *height ? CIEL_ERR_CORRUPT : 0;
    } else
        rc = image_provider_decode(read_image, &fd, &out, max_pixels, width, height, 0, 0, 0);
    if (rc)
        free(out);
    else
        *pixels = out;
    return rc;
}
