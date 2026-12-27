#include <ciel/api.h>
#include <ciel/string.h>
#include "internal.h"

static int index_fd(unsigned origin)
{
    if (origin == CIEL_LIBRARY_SYSTEM)
        return ciel_open("/system/registry/libraries.idx");
    char path[CIEL_PATH_MAX];
    return ciel_path(CIEL_APP_BUNDLE, "lib/libraries.idx", path, sizeof(path)) ?
           -1 : ciel_open(path);
}

static int valid(const ciel_format_t *r, unsigned family, unsigned caps)
{
    return r->version == 1 && r->family == family && r->abi == 1 &&
           r->capabilities == CIEL_DECODE && (r->capabilities & caps) == caps &&
           r->length && r->length <= 8 && r->offset + r->length <= 64 &&
           *r->format && !r->format[11] && *r->mime && !r->mime[23] &&
           *r->soname && !r->soname[63];
}

static int scan(unsigned family, unsigned caps, ciel_format_t *out, unsigned capacity,
                ciel_input_t *in, const ciel_provider_t **chosen)
{
    unsigned used = 0;
    for (unsigned origin = CIEL_LIBRARY_BUNDLE; origin; origin--) {
        int fd = index_fd(origin);
        if (fd < 0)
            continue;
        for (unsigned i = 0; i < 32; i++) {
            ciel_format_t r;
            if (ciel_read(fd, &r, sizeof(r)) != sizeof(r))
                break;
            if (!valid(&r, family, caps))
                continue;
            if (!in) {
                unsigned j = 0;
                while (j < used && strcmp(out[j].format, r.format))
                    j++;
                if (j == used && used < capacity)
                    out[used++] = r;
                continue;
            }
            if (in->size < r.offset + r.length ||
                memcmp(in->prefix + r.offset, r.signature, r.length))
                continue;
            int h = ciel_dlopen_from(r.soname, origin);
            if (h < 1)
                continue;
            const ciel_provider_t *(*entry)(void) = ciel_dlsym(h, family == CIEL_IMAGE ?
                "ciel_image_codec_v1" : "ciel_audio_codec_v1");
            const ciel_provider_t *p = entry ? entry() : 0;
            unsigned size = family == CIEL_IMAGE ? sizeof(ciel_image_codec_t) :
                                                   sizeof(ciel_audio_codec_t);
            if (p && p->abi_version == 1 && p->struct_size >= size &&
                (p->capabilities & caps) == caps && p->identify &&
                p->identify(in->prefix, in->size)) {
                *chosen = p;
                ciel_close(fd);
                return h;
            }
            ciel_dlclose(h);
        }
        ciel_close(fd);
    }
    return in ? -1 : (int)used;
}

int ciel_formats(unsigned family, unsigned caps, ciel_format_t *out, unsigned capacity)
{
    return !out ? -1 : scan(family, caps, out, capacity, 0, 0);
}

int ciel_media_read(void *context, void *dst, unsigned n)
{
    ciel_input_t *in = context;
    if (in->pos == in->size)
        return in->read(in->context, dst, n);
    if (n > in->size - in->pos)
        n = in->size - in->pos;
    memcpy(dst, in->prefix + in->pos, n);
    in->pos += n;
    return n;
}

int media_probe_prefix(ciel_input_t *in)
{
    if (!in->read)
        return -1;
    while (in->size < sizeof(in->prefix)) {
        unsigned n = sizeof(in->prefix) - in->size;
        int got = in->read(in->context, in->prefix + in->size, n);
        if (got < 0 || (unsigned)got > n)
            return -1;
        if (!got)
            break;
        in->size += got;
    }
    return 0;
}

const ciel_provider_t *ciel_media_find(unsigned family, ciel_input_t *in, int *handle)
{
    const ciel_provider_t *p = 0;
    if (media_probe_prefix(in))
        return 0;
    *handle = scan(family, CIEL_DECODE, 0, 0, in, &p);
    return p;
}
