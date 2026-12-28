#include <ciel/api.h>
#include <ciel/media.h>
#include <ciel/string.h>
#include <jpeg.h>
#include <png.h>

static int read_file(void *ctx, void *dst, unsigned count)
{
    return ciel_read(*(int *)ctx, dst, count);
}

static int png_profile(const uint8_t *prefix)
{
    unsigned ct = prefix[25];
    return !memcmp(prefix, "\x89PNG\r\n\x1a\n", 8) && prefix[24] == 8 && !prefix[28] &&
           (ct == 0 || ct == 2 || ct == 3 || ct == 4 || ct == 6);
}

static int fit(media_read_fn read, void *ctx, uint32_t *pixels, unsigned capacity,
               unsigned max_w, unsigned max_h, unsigned *width, unsigned *height, unsigned budget)
{
    if (!read || !pixels || !capacity || !width || !height || !max_w || !max_h ||
        max_w > 4096 || max_h > 4096)
        return -1;
    ciel_input_t input = {.read = read, .context = ctx};
    while (input.size < 29) {
        unsigned want = 29 - input.size;
        int n = read(ctx, input.prefix + input.size, want);
        if (n < 0 || (unsigned)n > want)
            return -1;
        if (!n)
            break;
        input.size += n;
    }
    if (input.size == 29 && png_profile(input.prefix))
        return ciel_png_fit(ciel_media_read, &input, pixels, capacity,
                            max_w, max_h, width, height, budget);
    if (input.size < 2 || memcmp(input.prefix, "\xff\xd8", 2)) {
        if (ciel_image_decode(ciel_media_read, &input, pixels, capacity, width, height))
            return -1;
        return *width <= max_w && *height <= max_h ? 0 : -1;
    }
    /* Keep full-resolution chroma reconstruction when no scaling is
     * necessary and a seekable input can retry the lightweight decoder. */
    if (read == read_file) {
        unsigned w, h;
        int fd = *(int *)ctx;
        if (!ciel_jpeg_probe(ciel_media_read, &input, &w, &h, budget)) {
            if (w <= max_w && h <= max_h && w <= 320 && h <= 192 && w <= capacity / h &&
                !ciel_seek(fd, 0) && !ciel_image_decode(read_file, ctx, pixels, capacity, width, height))
                return 0;
            if (ciel_seek(fd, 0))
                return -1;
            return ciel_jpeg_fit(read_file, ctx, pixels, capacity, max_w, max_h, width, height, budget);
        }
        return -1;
    }
    return ciel_jpeg_fit(ciel_media_read, &input, pixels, capacity,
                         max_w, max_h, width, height, budget);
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
        ciel_seek(fd, 0) || ciel_image_decode(read_file, &fd, pixels, max_w * max_h, width, height))
        return -1;
    return *width <= max_w && *height <= max_h ? 0 : -1;
}

int ciel_image_thumbnail(media_read_fn read, void *ctx, uint32_t *pixels,
                         unsigned capacity, unsigned *width, unsigned *height)
{
    return fit(read, ctx, pixels, capacity, 192, 192, width, height, 2 * 1024 * 1024);
}
