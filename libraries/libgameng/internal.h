#ifndef GAMENG_INTERNAL_H
#define GAMENG_INTERNAL_H

#include <gameng.h>

void gameng_audio_play_phrase(const gameng_phrase_t *phrase);
void gameng_audio_play_sweep(const gameng_sweep_t *sweep);
bool gameng_audio_stream(void);
void gameng_audio_quiet(void);

#endif
