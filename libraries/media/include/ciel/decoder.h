#pragma once
#include <ciel/media.h>

#ifdef __cplusplus
extern "C" {
#endif
/* Each named accessor lives in its own DSO. Its table is borrowed for
 * the lifetime of that library. A null codec requests registry discovery. */
const ciel_audio_codec_t *ciel_wav_decoder(void);
const ciel_audio_codec_t *ciel_mp3_decoder(void);
const ciel_audio_codec_t *ciel_vorbis_decoder(void);
const ciel_audio_codec_t *ciel_flac_decoder(void);

int ciel_decoder_open(const ciel_audio_codec_t *codec, media_read_fn read,
                      void *context, ciel_sound_t *sound);
/* Borrow a regular file at offset zero. Keep sound and fd alive until close. */
int ciel_decoder_open_file(const ciel_audio_codec_t *codec, int fd, ciel_sound_t *sound);
/* Stereo PCM16. Returns frames read, zero at EOF or a negative error. */
int ciel_decoder_read(ciel_sound_t *sound, int16_t *stereo, unsigned frames);
int ciel_decoder_seek(ciel_sound_t *sound, unsigned frame);
void ciel_decoder_close(ciel_sound_t *sound);
#ifdef __cplusplus
}
#endif
