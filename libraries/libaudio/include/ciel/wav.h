#ifndef CIEL_USER_WAV_H
#define CIEL_USER_WAV_H

#include <stdint.h>

typedef int (*ciel_wav_reader_t)(void *context, void *buffer, unsigned count);

typedef struct {
    uint32_t sample_rate;
    uint32_t frames_remaining;
    uint16_t channels;
} ciel_wav_t;

/* Supports 16-bit PCM WAV with optional RIFF chunks. Leaves the reader at the PCM. */
int ciel_wav_open(ciel_wav_reader_t read, void *context, ciel_wav_t *wav);
/* Converts mono/stereo input to interleaved stereo signed 16-bit PCM. */
int ciel_wav_read(ciel_wav_reader_t read, void *context, ciel_wav_t *wav,
                   int16_t *stereo, unsigned capacity_frames);

#endif
