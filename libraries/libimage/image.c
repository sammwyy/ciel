#include <ciel/api.h>
#include <ciel/media.h>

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

int ciel_image_decode(media_read_fn read, void *ctx, uint32_t *pixels,
                      unsigned capacity, unsigned *width, unsigned *height)
{
    if (!pixels || !width || !height)
        return -1;
    ciel_input_t input = { .read = read, .context = ctx };
    int handle;
    const ciel_image_codec_t *codec = (const void *)ciel_media_find(CIEL_IMAGE, &input, &handle);
    if (!codec)
        return -1;
    void *object = 0;
    int result = -1;
    unsigned w, h;
    if (codec->open && codec->decode && codec->close &&
        !codec->open(ciel_media_read, &input, &w, &h, &object)) {
        if (w && h && w <= 320 && h <= 192 && w <= capacity / h &&
            !codec->decode(object, pixels, capacity)) {
            *width = w;
            *height = h;
            result = 0;
        }
        codec->close(object);
    }
    ciel_dlclose(handle);
    return result;
}
