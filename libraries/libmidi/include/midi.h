#ifndef MIDI_H
#define MIDI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MIDI_RATE 22050
#define MIDI_TRACKS 8
#define MIDI_VOICES 12

typedef struct {
    const uint8_t *wave;
    uint16_t attack, decay, sustain, release;
    uint16_t loop, end;
    uint8_t program, root;
} midi_patch_t;

typedef struct {
    midi_patch_t patches[16];
    unsigned count;
} midi_bank_t;

typedef struct {
    const uint8_t *start, *pos, *end;
    uint32_t tick;
    uint8_t status;
} midi_track_t;

typedef struct {
    const midi_patch_t *patch;
    uint32_t phase, step, life;
    int level, target, slope;
    uint8_t channel, key, velocity, stage;
} midi_voice_t;

typedef struct {
    const midi_bank_t *bank;
    midi_track_t tracks[MIDI_TRACKS];
    midi_voice_t voices[MIDI_VOICES];
    uint8_t program[16], volume[16], pan[16];
    unsigned count, division, tempo, tick;
    uint64_t wait, fraction;
    bool loop, ended, error;
} midi_player_t;

/* Borrow immutable buffers for the lifetime of the bank/player. Sky profile:
 * single-zone mono SF2 presets with continuous loops at 11025 Hz. */
bool midi_bank_open(midi_bank_t *bank, const void *sf2, size_t bytes);
bool midi_open(midi_player_t *player, const midi_bank_t *bank,
               const void *smf, size_t bytes, bool loop);
void midi_effect(midi_player_t *player, unsigned program, unsigned key,
                 unsigned velocity, unsigned milliseconds);
/* Interleaved stereo S16, MIDI_RATE Hz. Separate gains in percent. */
void midi_render(midi_player_t *player, int16_t *out, unsigned frames,
                 unsigned music, unsigned effects);

#endif
