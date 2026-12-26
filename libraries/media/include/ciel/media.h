#ifndef CIEL_MEDIA_H
#define CIEL_MEDIA_H
#include <stdint.h>

enum { CIEL_IMAGE = 1, CIEL_AUDIO = 2, CIEL_DECODE = 1, CIEL_ENCODE = 2 };
typedef int (*media_read_fn)(void *, void *, unsigned);
typedef struct {
    uint8_t version, family, abi, capabilities, offset, length;
    char format[12], mime[24], soname[64];
    uint8_t signature[8];
} ciel_format_t;
typedef struct {
    media_read_fn read;
    void *context;
    uint8_t prefix[64];
    unsigned size, pos;
} ciel_input_t;

/* A retained stream wraps a borrowed reader. Only identify may reject a
 * candidate without consuming the stream. No seek is required for probing. */
typedef struct {
    unsigned abi_version, struct_size, capabilities;
    int (*identify)(const uint8_t *prefix, unsigned length);
} ciel_provider_t;
typedef struct {
    ciel_provider_t base;
    int (*open)(media_read_fn, void *, unsigned *, unsigned *, void **);
    int (*decode)(void *, uint32_t *pixels, unsigned capacity);
    void (*close)(void *);
} ciel_image_codec_t;
typedef struct ciel_sound ciel_sound_t;
typedef struct {
    ciel_provider_t base;
    int (*open)(ciel_sound_t *);
    int (*read)(ciel_sound_t *, int16_t *stereo, unsigned frames);
    int (*seek)(ciel_sound_t *, int fd, unsigned frame);
    void (*close)(ciel_sound_t *);
} ciel_audio_codec_t;
struct ciel_sound {
    ciel_input_t input;
    int handle;
    const ciel_audio_codec_t *codec;
    void *state;
    unsigned sample_rate, channels, frames_remaining, total;
};

int ciel_formats(unsigned family, unsigned caps, ciel_format_t *out, unsigned capacity);
int ciel_image_decode(media_read_fn, void *, uint32_t *, unsigned, unsigned *, unsigned *);
int ciel_sound_open(media_read_fn, void *, ciel_sound_t *);
int ciel_sound_read(ciel_sound_t *, int16_t *, unsigned);
int ciel_sound_seek(ciel_sound_t *, int fd, unsigned frame);
void ciel_sound_close(ciel_sound_t *);

int ciel_media_read(void *, void *, unsigned);
const ciel_provider_t *ciel_media_find(unsigned family, ciel_input_t *, int *handle);
#endif
