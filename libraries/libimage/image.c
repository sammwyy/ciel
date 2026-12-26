#include <ciel/api.h>
#include <ciel/media.h>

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
