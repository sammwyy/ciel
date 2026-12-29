#ifndef CIEL_UAPI_AUDIO_H
#define CIEL_UAPI_AUDIO_H

#include <stdint.h>

/* Input to the PCM device: interleaved unsigned 8-bit or signed LE 16-bit.
 * Mono is duplicated to stereo by the driver boundary. */
typedef struct {
    uint32_t sample_rate;
    uint16_t channels;
    uint16_t bits_per_sample;
} ciel_pcm_format_t;

#define CIEL_AUDIO_PAUSE  1u
#define CIEL_AUDIO_RESUME 2u
#define CIEL_AUDIO_DRAIN  3u
#define CIEL_AUDIO_QUEUED    4u
#define CIEL_AUDIO_CLOSE     5u
#define CIEL_AUDIO_AVAILABLE 6u

#endif
