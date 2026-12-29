#ifndef MIDI_INTERNAL_H
#define MIDI_INTERNAL_H

#include <stdint.h>

#define MIDI_ATT_MAX (15u << 16)
#define MIDI_ATT_100DB 1089000u

uint32_t midi_pow2_cents(int cents);
uint32_t midi_cb_to_att(int cb);
int midi_att_to_amp(uint32_t att);

#endif
