#ifndef CIEL_R3_AUDIO_H
#define CIEL_R3_AUDIO_H

#include <ciel/types.h>
#include <uapi/ciel/audio.h>

bool     audio_available(void);
void     audio_set_volume(unsigned volume);
void     audio_set_muted(bool muted);
bool     audio_is_muted(void);
unsigned audio_get_volume(void);
void     audio_beep(unsigned freq, unsigned ms);

#endif
