#ifndef MIDI_H
#define MIDI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    MIDI_RATE = 22050,
    MIDI_TRACKS = 24,
    MIDI_VOICES = 48,
    MIDI_ZONES = 640
};

typedef struct {
    const uint8_t *wave;
    uint32_t loop, loop_end, end, decay, release, sustain_att;
    uint16_t rate, delay, attack, hold, gain;
    uint16_t mod_attack, mod_hold, mod_decay, mod_release, mod_sustain;
    uint16_t filter_q, mod_lfo_delay, mod_lfo_inc;
    int16_t filter_fc, mod_env_fc, mod_env_pitch;
    int16_t mod_lfo_pitch, mod_lfo_fc, mod_lfo_vol;
    uint8_t lo_key, hi_key, lo_vel, hi_vel, root, mode, exclusive, scale_tuning;
    int8_t coarse, tune, pan;
} midi_patch_t;

typedef struct {
    midi_patch_t patches[MIDI_ZONES];
    uint16_t program_first[128], program_count[128];
    uint16_t drum_first, drum_count;
    unsigned count, zone_count;
} midi_bank_t;

typedef struct {
    const uint8_t *start, *pos, *end;
    uint32_t tick;
    uint8_t status;
} midi_track_t;

typedef struct {
    const midi_patch_t *patch;
    uint32_t pos, frac, step, life, amp, amp_slope, att, att_slope, hold_left;
    int32_t mod_val, mod_slope;
    int32_t ic1, ic2, a1, a2, a3;
    uint16_t delay_left, mod_hold_left, lfo_delay_left, lfo_phase, lfo_gain;
    uint8_t channel, key, velocity, stage, mod_stage, sustained, filtered;
} midi_voice_t;

typedef struct {
    const midi_bank_t *bank;
    midi_track_t tracks[MIDI_TRACKS];
    midi_voice_t voices[MIDI_VOICES];
    uint8_t program[16], volume[16], expression[16], pan[16], mod[16], sustain[16];
    uint8_t bend_range[16], rpn_msb[16], rpn_lsb[16];
    int16_t bend[16];
    unsigned count, division, tempo, tick, wait, rem, lfo_phase;
    bool loop, ended, error;
} midi_player_t;

/* Both opens borrow their input buffers. Keep them alive for playback. */
bool midi_bank_open(midi_bank_t *bank, const void *sf2, size_t size);
bool midi_live(midi_player_t *player, const midi_bank_t *bank);
void midi_message(midi_player_t *player, uint32_t message);
bool midi_open(midi_player_t *player, const midi_bank_t *bank,
               const void *smf, size_t size, bool loop);
void midi_effect(midi_player_t *player, unsigned program, unsigned key,
                 unsigned velocity, unsigned ms);
void midi_render(midi_player_t *player, int16_t *out, unsigned frames,
                 unsigned music, unsigned effects);

#endif
