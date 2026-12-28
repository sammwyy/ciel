#ifndef CIEL_MEDIA_H
#define CIEL_MEDIA_H
#include <ciel/formats.h>
#include <ciel/apps.h>

enum { CIEL_IMAGE = 1, CIEL_AUDIO = 2, CIEL_DECODE = 1, CIEL_ENCODE = 2 };
typedef int (*media_read_fn)(void *, void *, unsigned);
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
/* Optional v1 tail. Streaming callers never need a seekable descriptor. */
typedef struct {
    ciel_audio_codec_t codec;
    int (*prepare)(ciel_sound_t *, int fd);
} ciel_audio_file_codec_t;
struct ciel_sound {
    ciel_input_t input;
    int handle;
    const ciel_audio_codec_t *codec;
    void *state;
    unsigned sample_rate, channels, frames_remaining, total;
};

int ciel_formats(unsigned family, unsigned caps, ciel_format_t *out, unsigned capacity);
int ciel_image_decode(media_read_fn, void *, uint32_t *, unsigned, unsigned *, unsigned *);
/* Decode at native resolution. On success the caller owns *pixels (free). */
int ciel_image_load(int fd, uint32_t **pixels, unsigned *width, unsigned *height);
/* Same contract, but reject larger output with CIEL_ERR_MESSAGE_SIZE before allocation. */
int ciel_image_load_limit(int fd, uint32_t **pixels, unsigned *width, unsigned *height,
                          unsigned max_pixels);
/* Fit RGB(A) PNG rows or baseline JPEG tiles, or use the normal provider. */
int ciel_image_thumbnail(media_read_fn, void *, uint32_t *, unsigned, unsigned *, unsigned *);
/* Supply max_width * max_height pixels. Stream inputs need no seek. */
int ciel_image_fit_stream(media_read_fn, void *, uint32_t *, unsigned max_width,
                          unsigned max_height, unsigned *width, unsigned *height);
int ciel_image_fit(int fd, uint32_t *pixels, unsigned max_width, unsigned max_height,
                   unsigned *width, unsigned *height);
/* Uses the advisory preview cache. Supply a separate seekable descriptor. */
int ciel_image_preview(int fd, uint32_t *, unsigned, unsigned *, unsigned *);
typedef struct {
    char title[64], artist[40], album[40], genre[24], date[12], track[12];
    unsigned seconds;
} ciel_audio_tags_t;

/* Immutable records, indexed from zero. The cache belongs to the caller;
 * zero it before use. The scratch file is created only on overflow. */
typedef struct {
    char name[CIEL_NAME_MAX];
    ciel_audio_tags_t tags;
    unsigned folder;
} ciel_track_record_t;
enum { CIEL_TRACK_CACHE = 64 };
typedef struct {
    ciel_track_record_t entries[CIEL_TRACK_CACHE];
    unsigned keys[CIEL_TRACK_CACHE], count;
    int backing;
} ciel_track_index_t;
int ciel_track_append(ciel_track_index_t *, const ciel_track_record_t *, const char *scratch);
/* Borrowed until the next index operation. */
const ciel_track_record_t *ciel_track_get(ciel_track_index_t *, unsigned id);
void ciel_track_close(ciel_track_index_t *);
int ciel_track_valid(const ciel_track_record_t *);
/* Picture readers are borrowed only for the callback. Return zero on success.
 * The descriptor is rewound on return; use a separate open for live playback. */
typedef int (*ciel_picture_fn)(void *, media_read_fn, void *);
int ciel_audio_metadata(int fd, ciel_audio_tags_t *, ciel_picture_fn, void *);
/* Same pass as metadata; optional track gain in hundredths of a dB,
 * zero for missing or malformed tags. Does not extend the v1 tags struct. */
int ciel_audio_metadata_gain(int fd, ciel_audio_tags_t *, ciel_picture_fn, void *, int *gain);
enum { CIEL_GAIN_TRACK = 1, CIEL_GAIN_ALBUM = 2 };
typedef struct {
    int track, album; /* hundredths of a dB; check present even for zero */
    unsigned present, track_peak, album_peak; /* peaks in millionths of full scale */
} ciel_replaygain_t;
int ciel_audio_metadata_replaygain(int fd, ciel_audio_tags_t *, ciel_picture_fn, void *, ciel_replaygain_t *);
/* Album mode falls back to track gain. The peak cap precedes any manual EQ. */
int ciel_replaygain_db(const ciel_replaygain_t *, unsigned mode);
/* Local M3U/M3U8 and PLS entries, in file order. Paths are borrowed.
 * A nonzero callback return stops the scan. No recursion or URL requests. */
typedef int (*ciel_playlist_fn)(void *, const char *);
int ciel_playlist_read(int fd, const char *directory, int pls, ciel_playlist_fn entry, void *ctx);
int ciel_sound_open(media_read_fn, void *, ciel_sound_t *);
/* Borrows a regular file positioned at the beginning until sound_close. */
int ciel_sound_open_file(int fd, ciel_sound_t *);
int ciel_sound_read(ciel_sound_t *, int16_t *, unsigned);
int ciel_sound_seek(ciel_sound_t *, int fd, unsigned frame);
void ciel_sound_close(ciel_sound_t *);

/* In-place interleaved S16 stereo. Zero the state on track change or seek.
 * Band adjustments are whole dB; track gain is in hundredths of a dB. */
typedef struct { int low[2], upper[2]; } ciel_eq_t;
void ciel_audio_equalize(ciel_eq_t *eq, int16_t *samples, unsigned frames, unsigned rate,
                         int track_gain, int bass, int mid, int treble);

int ciel_media_read(void *, void *, unsigned);
int ciel_media_descriptor(const ciel_input_t *input);
const ciel_provider_t *ciel_media_find(unsigned family, ciel_input_t *, int *handle);
#endif
