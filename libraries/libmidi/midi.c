#include <midi.h>
#include <string.h>
#include "internal.h"

enum { DELAY, ATTACK, HOLD, DECAY, SUSTAIN, RELEASE, FX = 16, DRUM_CH = 9 };

uint32_t midi_pow2_cents(int cents)
{
    static const uint32_t semi[12] = {
        65536, 69433, 73562, 77936, 82570, 87480,
        92682, 98193, 104032, 110218, 116772, 123715
    };
    static const uint16_t cent[100] = {
           0,   38,   76,  114,  152,  190,  228,  266,  304,  342,
         380,  418,  456,  494,  532,  570,  608,  647,  685,  723,
         761,  800,  838,  876,  915,  953,  992, 1030, 1069, 1107,
        1146, 1184, 1223, 1261, 1300, 1338, 1377, 1416, 1454, 1493,
        1532, 1571, 1609, 1648, 1687, 1726, 1765, 1804, 1842, 1881,
        1920, 1959, 1998, 2037, 2076, 2115, 2155, 2194, 2233, 2272,
        2311, 2350, 2390, 2429, 2468, 2507, 2547, 2586, 2625, 2665,
        2704, 2744, 2783, 2823, 2862, 2902, 2941, 2981, 3020, 3060,
        3099, 3139, 3179, 3219, 3258, 3298, 3338, 3378, 3417, 3457,
        3497, 3537, 3577, 3617, 3657, 3697, 3737, 3777, 3817, 3857,
    };
    if (cents < -19200)
        cents = -19200;
    else if (cents > 14400)
        cents = 14400;
    int octave = cents >= 0 ? cents / 1200 : -((-cents + 1199) / 1200);
    int rem = cents - octave * 1200;
    uint32_t base = semi[rem / 100];
    uint32_t ratio = base + ((base * cent[rem % 100]) >> 16);
    if (octave < 0)
        return ratio >> -octave;
    if (octave >= 15)
        return UINT32_MAX;
    return ratio << octave;
}

uint32_t midi_cb_to_att(int cb)
{
    if (cb <= 0)
        return 0;
    uint32_t att = (uint32_t)cb * 1089u;
    return att > MIDI_ATT_MAX ? MIDI_ATT_MAX : att;
}

int midi_att_to_amp(uint32_t att)
{
    static const uint16_t exp2_neg[64] = {
        32768, 32415, 32066, 31720, 31379, 31041, 30706, 30376,
        30048, 29725, 29405, 29088, 28774, 28464, 28158, 27855,
        27554, 27258, 26964, 26674, 26386, 26102, 25821, 25543,
        25268, 24995, 24726, 24460, 24196, 23936, 23678, 23423,
        23170, 22921, 22674, 22430, 22188, 21949, 21713, 21479,
        21247, 21019, 20792, 20568, 20347, 20127, 19911, 19696,
        19484, 19274, 19066, 18861, 18658, 18457, 18258, 18061,
        17867, 17674, 17484, 17296, 17109, 16925, 16743, 16562,
    };
    unsigned oct = att >> 16;
    if (oct >= 15)
        return 0;
    return exp2_neg[(att >> 10) & 63] >> oct;
}

static void update_svf(midi_voice_t *v, int fc_cents, unsigned q_cb)
{
    static const uint16_t svf_g[101] = {
           15,    16,    17,    18,    19,    20,    21,    23,    24,    25,
           27,    29,    30,    32,    34,    36,    38,    40,    43,    45,
           48,    51,    54,    57,    61,    64,    68,    72,    76,    81,
           86,    91,    96,   102,   108,   114,   121,   128,   136,   144,
          153,   162,   171,   182,   193,   204,   216,   229,   243,   257,
          272,   289,   306,   324,   344,   364,   386,   409,   433,   459,
          487,   516,   547,   580,   615,   652,   692,   734,   779,   826,
          877,   931,   988,  1049,  1115,  1184,  1259,  1339,  1425,  1517,
         1616,  1722,  1838,  1962,  2098,  2246,  2407,  2585,  2781,  2998,
         3241,  3515,  3827,  4185,  4601,  5094,  5688,  6422,  7355,  8590,
        10315,
    };
    static const uint16_t svf_k[25] = {
        5793, 5469, 5163, 4874, 4601, 4344, 4101, 3871, 3655, 3450,
        3257, 3075, 2903, 2741, 2587, 2443, 2306, 2177, 2055, 1940,
        1832, 1729, 1633, 1541, 1455,
    };
    if (fc_cents >= 12100 && q_cb == 0) {
        v->filtered = 0;
        return;
    }
    if (fc_cents < 2000) fc_cents = 2000;
    if (fc_cents > 12000) fc_cents = 12000;
    unsigned idx = (unsigned)(fc_cents - 2000) / 100u;
    unsigned frac = (unsigned)(fc_cents - 2000) % 100u;
    uint32_t g = svf_g[idx];
    if (idx < 100 && frac)
        g += ((uint32_t)(svf_g[idx + 1] - g) * frac) / 100u;
    unsigned qi = q_cb / 5u;
    if (qi > 24) qi = 24;
    uint32_t k = svf_k[qi];
    uint32_t denom = (1u << 24) + g * (g + k);
    uint32_t a1 = (1u << 30) / (denom >> 9);
    uint32_t a2 = (g * a1) >> 12;
    uint32_t a3 = (g * a2) >> 12;
    v->a1 = (int32_t)a1;
    v->a2 = (int32_t)a2;
    v->a3 = (int32_t)a3;
    v->filtered = 1;
}

static uint32_t env_slope(uint32_t frames)
{
    if (!frames)
        return MIDI_ATT_100DB;
    uint32_t s = MIDI_ATT_100DB / frames;
    return s ? s : 1;
}

static void release_voice(midi_voice_t *v, uint32_t frames)
{
    if (!v->patch)
        return;
    if (v->stage == DELAY) {
        v->patch = NULL;
        return;
    }
    if (v->stage == ATTACK) {
        unsigned a = v->amp >> 8;
        if (a <= 1) {
            v->patch = NULL;
            return;
        }
        unsigned oct = 0;
        while (a < 16384 && oct < 15) {
            a <<= 1;
            oct++;
        }
        uint32_t frac = a >= 32768 ? 0 : ((32768u - a) << 2);
        v->att = (oct << 16) + frac;
    }
    uint32_t slope = env_slope(frames);
    if (v->stage != RELEASE || slope > v->att_slope)
        v->att_slope = slope;
    v->stage = RELEASE;
    v->sustained = 0;
    if (v->mod_stage != RELEASE) {
        v->mod_stage = RELEASE;
        v->mod_slope = v->patch->mod_release ? (int32_t)(v->mod_val / v->patch->mod_release) : v->mod_val;
        if (v->mod_val > 0 && !v->mod_slope)
            v->mod_slope = 1;
    }
}

static void release(midi_voice_t *v)
{
    if (v->patch && v->stage != RELEASE)
        release_voice(v, v->patch->release);
}

static int lfo_tri16(uint16_t phase)
{
    if (phase < 16384u)
        return (int)(phase >> 7);
    if (phase < 49152u)
        return 256 - (int)(phase >> 7);
    return (int)(phase >> 7) - 512;
}

static int lfo_tri(unsigned phase)
{
    unsigned p = phase & 4095u;
    if (p < 1024)
        return (int)(p >> 4);
    if (p < 3072)
        return 128 - (int)(p >> 4);
    return (int)(p >> 4) - 256;
}

static uint32_t voice_step(const midi_player_t *p, const midi_voice_t *v, int extra_cents)
{
    const midi_patch_t *patch = v->patch;
    int cents = ((int)v->key - (int)patch->root) * (int)patch->scale_tuning +
                patch->coarse * 100 + patch->tune + extra_cents;
    if (v->channel < 16) {
        int range = p->bend_range[v->channel];
        if (!range)
            range = 2;
        cents += ((int)p->bend[v->channel] * range * 100) / 8192;
        if (p->mod[v->channel] && v->channel != DRUM_CH)
            cents += (lfo_tri(p->lfo_phase) * (int)p->mod[v->channel]) >> 7;
    }
    uint64_t ratio = midi_pow2_cents(cents);
    uint64_t step = (ratio * patch->rate) / MIDI_RATE;
    return step > 0x0fffffffu ? 0x0fffffffu : (uint32_t)step;
}

static void voice_control(const midi_player_t *p, midi_voice_t *v)
{
    const midi_patch_t *patch = v->patch;
    /* Step modulation envelope at control rate (16-sample blocks). */
    if (v->mod_stage == ATTACK) {
        v->mod_val += v->mod_slope;
        if (v->mod_val >= 32768) {
            v->mod_val = 32768;
            if (patch->mod_hold) {
                v->mod_stage = HOLD;
                v->mod_hold_left = patch->mod_hold;
            } else if (patch->mod_sustain < 32768) {
                v->mod_stage = DECAY;
                v->mod_slope = (int32_t)((32768 - (int)patch->mod_sustain) / patch->mod_decay);
                if (!v->mod_slope) v->mod_slope = 1;
            } else {
                v->mod_stage = SUSTAIN;
            }
        }
    } else if (v->mod_stage == HOLD) {
        if (!--v->mod_hold_left) {
            if (patch->mod_sustain < 32768) {
                v->mod_stage = DECAY;
                v->mod_slope = (int32_t)((32768 - (int)patch->mod_sustain) / patch->mod_decay);
                if (!v->mod_slope) v->mod_slope = 1;
            } else {
                v->mod_stage = SUSTAIN;
            }
        }
    } else if (v->mod_stage == DECAY) {
        v->mod_val -= v->mod_slope;
        if (v->mod_val <= (int32_t)patch->mod_sustain) {
            v->mod_val = (int32_t)patch->mod_sustain;
            v->mod_stage = SUSTAIN;
        }
    } else if (v->mod_stage == RELEASE) {
        v->mod_val -= v->mod_slope;
        if (v->mod_val < 0)
            v->mod_val = 0;
    }

    int lfo = 0;
    if (patch->mod_lfo_pitch || patch->mod_lfo_fc || patch->mod_lfo_vol) {
        if (v->lfo_delay_left) {
            v->lfo_delay_left--;
        } else {
            v->lfo_phase = (uint16_t)(v->lfo_phase + patch->mod_lfo_inc);
            lfo = lfo_tri16(v->lfo_phase);
        }
    }

    if (patch->mod_lfo_vol && lfo) {
        int cb = (lfo * patch->mod_lfo_vol) >> 7;
        if (cb < 0) {
            v->lfo_gain = (uint16_t)midi_att_to_amp(midi_cb_to_att(-cb));
        } else {
            /* Gentle upward modulation capped at +6 dB. */
            int boost = cb > 60 ? 60 : cb;
            v->lfo_gain = (uint16_t)(32768 + (boost * 32768) / 120);
        }
    } else {
        v->lfo_gain = 32768;
    }

    if (patch->filter_fc < 12100 || patch->filter_q || patch->mod_env_fc || patch->mod_lfo_fc) {
        int fc = patch->filter_fc;
        if (patch->mod_env_fc)
            fc += (int)(((int32_t)v->mod_val * patch->mod_env_fc) >> 15);
        if (patch->mod_lfo_fc && lfo)
            fc += (lfo * patch->mod_lfo_fc) >> 7;
        /* SF2 default modulator: softer velocity slightly darkens filtered voices. */
        if (v->velocity < 127 && patch->filter_fc < 12100)
            fc -= (int)(127 - v->velocity) * 12;
        update_svf(v, fc, patch->filter_q);
    }

    int extra_pitch = 0;
    if (patch->mod_env_pitch)
        extra_pitch += (int)(((int32_t)v->mod_val * patch->mod_env_pitch) >> 15);
    if (patch->mod_lfo_pitch && lfo)
        extra_pitch += (lfo * patch->mod_lfo_pitch) >> 7;
    if (extra_pitch || (v->channel < 16 && v->channel != DRUM_CH && p->mod[v->channel]))
        v->step = voice_step(p, v, extra_pitch);
}

static midi_voice_t *alloc_voice(midi_player_t *p)
{
    midi_voice_t *releasing = NULL, *active = p->voices;
    for (unsigned i = 0; i < MIDI_VOICES; i++) {
        midi_voice_t *v = &p->voices[i];
        if (!v->patch)
            return v;
        if (v->stage == RELEASE) {
            if (!releasing || v->att > releasing->att)
                releasing = v;
        } else if (active->patch) {
            uint32_t va = v->stage <= ATTACK ? 0 : v->att;
            uint32_t aa = active->stage <= ATTACK ? 0 : active->att;
            if (va > aa)
                active = v;
        }
    }
    return releasing ? releasing : active;
}

static void note_off(midi_player_t *p, unsigned ch, unsigned key)
{
    bool hold = ch < 16 && p->sustain[ch];
    for (unsigned i = 0; i < MIDI_VOICES; i++) {
        midi_voice_t *v = &p->voices[i];
        if (!v->patch || v->channel != ch || v->key != key || v->stage == RELEASE)
            continue;
        if (ch == DRUM_CH && v->patch->mode == 0)
            continue;
        if (hold)
            v->sustained = 1;
        else
            release(v);
    }
}

static void start_zone(midi_player_t *p, const midi_patch_t *patch, unsigned ch,
                       unsigned key, unsigned velocity, unsigned life)
{
    if (ch == DRUM_CH && patch->exclusive) {
        for (unsigned i = 0; i < MIDI_VOICES; i++) {
            midi_voice_t *v = &p->voices[i];
            if (v->patch && v->channel == ch && v->patch->exclusive == patch->exclusive)
                release_voice(v, 110);
        }
    }
    midi_voice_t *slot = alloc_voice(p);
    *slot = (midi_voice_t){
        .patch = patch,
        .key = (uint8_t)key,
        .velocity = (uint8_t)velocity,
        .channel = (uint8_t)ch,
        .life = life,
        .lfo_delay_left = patch->mod_lfo_delay,
        .lfo_gain = 32768,
    };
    if (patch->delay) {
        slot->stage = DELAY;
        slot->delay_left = patch->delay;
    } else if (patch->attack <= 1) {
        slot->amp = 32768u << 8;
        slot->att = 0;
        if (patch->hold) {
            slot->stage = HOLD;
            slot->hold_left = patch->hold;
        } else if (patch->sustain_att) {
            slot->stage = DECAY;
            slot->att_slope = env_slope(patch->decay);
        } else {
            slot->stage = SUSTAIN;
        }
    } else {
        slot->stage = ATTACK;
        slot->amp = 0;
        slot->amp_slope = (32768u << 8) / patch->attack;
        if (!slot->amp_slope)
            slot->amp_slope = 1;
    }

    if (patch->mod_attack == 0) {
        slot->mod_val = 32768;
        if (patch->mod_hold) {
            slot->mod_stage = HOLD;
            slot->mod_hold_left = patch->mod_hold;
        } else if (patch->mod_sustain < 32768) {
            slot->mod_stage = DECAY;
            slot->mod_slope = (int32_t)((32768 - (int)patch->mod_sustain) / patch->mod_decay);
            if (!slot->mod_slope) slot->mod_slope = 1;
        } else {
            slot->mod_stage = SUSTAIN;
        }
    } else {
        slot->mod_stage = ATTACK;
        slot->mod_val = 0;
        slot->mod_slope = (int32_t)(32768u / patch->mod_attack);
        if (!slot->mod_slope) slot->mod_slope = 1;
    }

    int extra_pitch = patch->mod_env_pitch ? (int)(((int32_t)slot->mod_val * patch->mod_env_pitch) >> 15) : 0;
    slot->step = voice_step(p, slot, extra_pitch);
    if (patch->filter_fc < 12100 || patch->filter_q || patch->mod_env_fc || patch->mod_lfo_fc) {
        int fc = patch->filter_fc;
        if (patch->mod_env_fc)
            fc += (int)(((int32_t)slot->mod_val * patch->mod_env_fc) >> 15);
        if (velocity < 127 && patch->filter_fc < 12100)
            fc -= (int)(127 - velocity) * 12;
        update_svf(slot, fc, patch->filter_q);
    }
}

static void note(midi_player_t *p, unsigned ch, unsigned program, unsigned key,
                 unsigned velocity, unsigned life)
{
    if (!velocity) {
        note_off(p, ch, key);
        return;
    }
    const midi_bank_t *bank = p->bank;
    unsigned first = 0, count = 0;
    if (ch == DRUM_CH && bank->drum_count) {
        first = bank->drum_first;
        count = bank->drum_count;
    } else if (program < 128 && bank->program_count[program]) {
        first = bank->program_first[program];
        count = bank->program_count[program];
    } else if (bank->program_count[0]) {
        first = bank->program_first[0];
        count = bank->program_count[0];
    } else if (bank->zone_count) {
        first = 0;
        count = 1;
    } else {
        return;
    }

    if (ch != DRUM_CH) {
        for (unsigned i = 0; i < MIDI_VOICES; i++) {
            midi_voice_t *v = &p->voices[i];
            if (v->patch && v->channel == ch && v->key == key && v->stage != RELEASE)
                release(v);
        }
    }

    /* Trigger all matching zones (supports stereo L/R pairs and multi-layer presets). */
    unsigned triggered = 0;
    const midi_patch_t *fallback = NULL;
    unsigned best_dist = 256;
    for (unsigned i = 0; i < count; i++) {
        const midi_patch_t *z = &bank->patches[first + i];
        if (key >= z->lo_key && key <= z->hi_key && velocity >= z->lo_vel && velocity <= z->hi_vel) {
            start_zone(p, z, ch, key, velocity, life);
            triggered++;
        } else if (!triggered) {
            unsigned d = key < z->lo_key ? z->lo_key - key : key > z->hi_key ? key - z->hi_key : 0;
            if (d < best_dist) {
                best_dist = d;
                fallback = z;
            }
        }
    }
    if (!triggered && fallback)
        start_zone(p, fallback, ch, key, velocity, life);
}

static void reset_channels(midi_player_t *p)
{
    memset(p->program, 0, sizeof(p->program));
    memset(p->volume, 100, sizeof(p->volume));
    memset(p->expression, 127, sizeof(p->expression));
    memset(p->pan, 64, sizeof(p->pan));
    memset(p->mod, 0, sizeof(p->mod));
    memset(p->sustain, 0, sizeof(p->sustain));
    memset(p->bend, 0, sizeof(p->bend));
    memset(p->bend_range, 2, sizeof(p->bend_range));
    memset(p->rpn_msb, 127, sizeof(p->rpn_msb));
    memset(p->rpn_lsb, 127, sizeof(p->rpn_lsb));
}

static void channel_event(midi_player_t *p, unsigned op, unsigned ch, unsigned a, unsigned b)
{
    if (op == 8 || (op == 9 && !b))
        note_off(p, ch, a);
    else if (op == 9)
        note(p, ch, p->program[ch], a, b, 0);
    else if (op == 12)
        p->program[ch] = (uint8_t)a;
    else if (op == 14) {
        p->bend[ch] = (int16_t)(((int)b << 7 | (int)a) - 8192);
        for (unsigned i = 0; i < MIDI_VOICES; i++)
            if (p->voices[i].patch && p->voices[i].channel == ch)
                p->voices[i].step = voice_step(p, &p->voices[i], 0);
    } else if (op == 11) {
        if (a == 1)
            p->mod[ch] = (uint8_t)b;
        else if (a == 6 && !p->rpn_msb[ch] && !p->rpn_lsb[ch])
            p->bend_range[ch] = (uint8_t)(b ? (b > 24 ? 24 : b) : 2);
        else if (a == 7)
            p->volume[ch] = (uint8_t)b;
        else if (a == 10)
            p->pan[ch] = (uint8_t)b;
        else if (a == 11)
            p->expression[ch] = (uint8_t)b;
        else if (a == 64) {
            p->sustain[ch] = b >= 64;
            if (!p->sustain[ch]) {
                for (unsigned i = 0; i < MIDI_VOICES; i++)
                    if (p->voices[i].patch && p->voices[i].channel == ch && p->voices[i].sustained)
                        release(&p->voices[i]);
            }
        } else if (a == 100)
            p->rpn_lsb[ch] = (uint8_t)b;
        else if (a == 101)
            p->rpn_msb[ch] = (uint8_t)b;
        else if (a == 120) {
            for (unsigned i = 0; i < MIDI_VOICES; i++)
                if (p->voices[i].patch && p->voices[i].channel == ch)
                    release_voice(&p->voices[i], 110);
        } else if (a == 121) {
            p->bend[ch] = 0;
            p->mod[ch] = 0;
            p->expression[ch] = 127;
            p->sustain[ch] = 0;
            p->bend_range[ch] = 2;
            p->rpn_msb[ch] = p->rpn_lsb[ch] = 127;
            for (unsigned i = 0; i < MIDI_VOICES; i++) {
                midi_voice_t *v = &p->voices[i];
                if (v->patch && v->channel == ch) {
                    if (v->sustained)
                        release(v);
                    v->step = voice_step(p, v, 0);
                }
            }
        } else if (a == 123) {
            for (unsigned i = 0; i < MIDI_VOICES; i++)
                if (p->voices[i].patch && p->voices[i].channel == ch)
                    release(&p->voices[i]);
        }
    }
}

void midi_effect(midi_player_t *p, unsigned program, unsigned key,
                 unsigned velocity, unsigned ms)
{
    if (p && p->bank && key < 128 && velocity <= 127 && ms && ms <= 60000)
        note(p, FX, program, key, velocity, ms * MIDI_RATE / 1000);
}

bool midi_live(midi_player_t *p, const midi_bank_t *bank)
{
    if (!p || !bank || !bank->count)
        return false;
    *p = (midi_player_t){.bank = bank, .ended = true};
    reset_channels(p);
    return true;
}

void midi_message(midi_player_t *p, uint32_t message)
{
    if (!p || !p->bank)
        return;
    unsigned status = message & 0xffu;
    unsigned a = (message >> 8) & 0x7fu;
    unsigned b = (message >> 16) & 0x7fu;
    unsigned op = status >> 4, ch = status & 15;
    if (!status || op < 8 || status >= 0xf0)
        return;
    channel_event(p, op, ch, a, b);
}

static unsigned be16(const uint8_t *p) { return p[0]*256u+p[1]; }
static unsigned be32(const uint8_t *p) { return be16(p)*65536u+be16(p+2); }

static bool vlq(midi_track_t *t, unsigned *value)
{
    *value = 0;
    for (int i = 0; i < 4 && t->pos < t->end; i++) {
        uint8_t b = *t->pos++;
        *value = (*value << 7) | (b & 127);
        if (!(b & 128))
            return true;
    }
    return false;
}

static bool delta(midi_track_t *t)
{
    unsigned ticks;
    if (!vlq(t, &ticks) || ticks >= UINT32_MAX-t->tick)
        return false;
    t->tick += ticks;
    return true;
}

static bool rewind_tracks(midi_player_t *p)
{
    reset_channels(p);
    p->tempo = 500000;
    p->tick = 0;
    for (unsigned i = 0; i < p->count; i++) {
        midi_track_t *t = &p->tracks[i];
        t->pos = t->start;
        t->tick = t->status = 0;
        if (!delta(t))
            return false;
    }
    return true;
}

bool midi_open(midi_player_t *p, const midi_bank_t *bank, const void *smf, size_t n, bool loop)
{
    const uint8_t *s = smf;
    if (!p || !bank || !bank->count || !s || n < 14 || memcmp(s, "MThd", 4) ||
        be32(s+4) != 6 || be16(s+8) > 1 || !be16(s+10) || be16(s+10) > MIDI_TRACKS ||
        (!be16(s+8) && be16(s+10) != 1) || !be16(s+12) || (s[12]&128))
        return false;
    *p = (midi_player_t){.bank=bank, .division=be16(s+12), .count=be16(s+10), .loop=loop};
    s += 14;
    n -= 14;
    for (unsigned i = 0; i < p->count; i++) {
        if (n < 8 || memcmp(s, "MTrk", 4) || be32(s+4) > n-8)
            return false;
        size_t bytes = be32(s+4);
        p->tracks[i].start = s+8;
        s += bytes+8;
        n -= bytes+8;
        p->tracks[i].end = s;
    }
    return rewind_tracks(p);
}

static bool event(midi_player_t *p, midi_track_t *t)
{
    if (t->pos == t->end)
        return false;
    unsigned status = t->status;
    if (*t->pos & 128)
        status = *t->pos++;
    if (status >= 0xf0) {
        t->status = 0;
        if (status != 0xff && status != 0xf0 && status != 0xf7)
            return false;
        if (t->pos == t->end)
            return false;
        unsigned type = status == 0xff ? *t->pos++ : 256, bytes;
        if (!vlq(t, &bytes) || bytes > (size_t)(t->end-t->pos))
            return false;
        if (type == 0x2f) {
            t->tick = UINT32_MAX;
            return bytes == 0;
        }
        if (type == 0x51) {
            if (bytes != 3)
                return false;
            p->tempo = t->pos[0]*65536u + be16(t->pos+1);
            if (!p->tempo)
                return false;
        }
        t->pos += bytes;
        return delta(t);
    }
    if (status < 0x80)
        return false;
    t->status = (uint8_t)status;
    unsigned op = status >> 4, ch = status & 15, need = op == 12 || op == 13 ? 1 : 2;
    if ((size_t)(t->end-t->pos) < need)
        return false;
    unsigned a = *t->pos++, b = need == 2 ? *t->pos++ : 0;
    if ((a | b) & 128)
        return false;
    channel_event(p, op, ch, a, b);
    return delta(t);
}

static void end_notes(midi_player_t *p)
{
    for (unsigned i = 0; i < MIDI_VOICES; i++)
        if (p->voices[i].patch && p->voices[i].channel != FX)
            release(&p->voices[i]);
}

static bool schedule(midi_player_t *p)
{
    for (unsigned steps = 0; steps < 4096; steps++) {
        midi_track_t *next = NULL;
        for (unsigned i = 0; i < p->count; i++)
            if (p->tracks[i].tick != UINT32_MAX && (!next || p->tracks[i].tick < next->tick))
                next = &p->tracks[i];
        if (!next) {
            end_notes(p);
            if (!p->loop) {
                p->ended = true;
                return true;
            }
            if (!rewind_tracks(p))
                return false;
            continue;
        }
        if (next->tick > p->tick) {
            uint64_t denom = (uint64_t)p->division * 1000000u;
            uint64_t num = (uint64_t)(next->tick-p->tick) * p->tempo * MIDI_RATE + p->rem;
            p->tick = next->tick;
            p->wait = (unsigned)(num / denom);
            p->rem = (unsigned)(num % denom);
            if (p->wait)
                return true;
        } else if (!event(p, next))
            return false;
    }
    return false;
}

static int sample(const uint8_t *wave, unsigned index)
{
    wave += 2*index;
    return (int16_t)(wave[0] | wave[1]<<8);
}

static int voice(midi_voice_t *v)
{
    const midi_patch_t *patch = v->patch;
    if (v->life && !--v->life) {
        /* Sound effects release snappily (<= 350 ms) so timed cues finish cleanly. */
        uint32_t rel = patch->release > (MIDI_RATE / 3u) ? (MIDI_RATE / 3u) : patch->release;
        release_voice(v, rel);
    }

    int amp;
    if (v->stage == DELAY) {
        if (!--v->delay_left) {
            if (patch->attack <= 1) {
                v->amp = 32768u << 8;
                v->att = 0;
                if (patch->hold) {
                    v->stage = HOLD;
                    v->hold_left = patch->hold;
                } else if (patch->sustain_att) {
                    v->stage = DECAY;
                    v->att_slope = env_slope(patch->decay);
                } else {
                    v->stage = SUSTAIN;
                }
            } else {
                v->stage = ATTACK;
                v->amp = 0;
                v->amp_slope = (32768u << 8) / patch->attack;
                if (!v->amp_slope) v->amp_slope = 1;
            }
        }
        return 0;
    } else if (v->stage == ATTACK) {
        v->amp += v->amp_slope;
        if (v->amp >= (32768u << 8)) {
            v->amp = 32768u << 8;
            v->att = 0;
            if (patch->hold) {
                v->stage = HOLD;
                v->hold_left = patch->hold;
            } else if (patch->sustain_att) {
                v->stage = DECAY;
                v->att_slope = env_slope(patch->decay);
            } else {
                v->stage = SUSTAIN;
            }
        }
        amp = (int)(v->amp >> 8);
    } else if (v->stage == HOLD) {
        if (!--v->hold_left) {
            if (patch->sustain_att) {
                v->stage = DECAY;
                v->att_slope = env_slope(patch->decay);
            } else {
                v->stage = SUSTAIN;
            }
        }
        amp = 32768;
    } else if (v->stage == DECAY) {
        v->att += v->att_slope;
        if (v->att >= patch->sustain_att) {
            v->att = patch->sustain_att;
            if (v->att >= MIDI_ATT_MAX) {
                v->patch = NULL;
                return 0;
            }
            v->stage = SUSTAIN;
        }
        amp = midi_att_to_amp(v->att);
    } else if (v->stage == SUSTAIN) {
        amp = midi_att_to_amp(v->att);
    } else {
        v->att += v->att_slope;
        if (v->att >= MIDI_ATT_MAX) {
            v->patch = NULL;
            return 0;
        }
        amp = midi_att_to_amp(v->att);
    }

    bool looping = (patch->mode == 1) || (patch->mode == 3 && v->stage != RELEASE);
    uint32_t index = v->pos;
    if (index >= patch->end) {
        v->patch = NULL;
        return 0;
    }
    int mix = (int)(v->frac >> 8);
    int a = sample(patch->wave, index);
    int b;
    if (looping && index + 1 >= patch->loop_end)
        b = sample(patch->wave, patch->loop);
    else if (index + 1 >= patch->end)
        b = 0;
    else
        b = sample(patch->wave, index + 1);

    uint32_t next = v->frac + v->step;
    v->pos += next >> 16;
    v->frac = next & 0xffffu;
    if (looping) {
        if (v->pos >= patch->loop_end) {
            uint32_t len = patch->loop_end - patch->loop;
            while (v->pos >= patch->loop_end)
                v->pos -= len;
        }
    } else if (v->pos >= patch->end) {
        v->patch = NULL;
    }

    int32_t s = a + (((b - a) * mix) >> 8);
    if (v->filtered) {
        int32_t v3 = s - v->ic2;
        int32_t v1 = (v->a1 * v->ic1 + v->a2 * v3) >> 15;
        int32_t v2 = v->ic2 + ((v->a2 * v->ic1 + v->a3 * v3) >> 15);
        v->ic1 = (v1 << 1) - v->ic1;
        v->ic2 = (v2 << 1) - v->ic2;
        s = v2;
    }
    int vel = ((int)v->velocity * ((int)v->velocity + 127)) >> 8;
    int g = (amp * (int)patch->gain) >> 15;
    if (v->lfo_gain != 32768)
        g = (g * (int)v->lfo_gain) >> 15;
    return (int)(((s * g) >> 15) * vel >> 7);
}

static int16_t soft_clip(int x)
{
    int sign = x < 0 ? -1 : 1;
    int a = x < 0 ? -x : x;
    if (a > 24576) {
        int over = a - 24576;
        a = 24576 + (over * 7600) / (over + 7600);
    }
    return (int16_t)(sign * a);
}

void midi_render(midi_player_t *p, int16_t *out, unsigned frames, unsigned music, unsigned effects)
{
    int song = music > 100 ? 100 : (int)music;
    int fx = effects > 100 ? 100 : (int)effects;
    while (frames--) {
        if (!p->ended && !p->wait && !schedule(p)) {
            p->error = p->ended = true;
            end_notes(p);
        }
        if (p->wait)
            p->wait--;
        if (!(++p->lfo_phase & 15u)) {
            for (unsigned i = 0; i < MIDI_VOICES; i++) {
                midi_voice_t *v = &p->voices[i];
                if (v->patch)
                    voice_control(p, v);
            }
        }
        int left = 0, right = 0;
        for (unsigned i = 0; i < MIDI_VOICES; i++) {
            midi_voice_t *v = &p->voices[i];
            if (!v->patch)
                continue;
            unsigned ch = v->channel;
            const midi_patch_t *patch = v->patch;
            int value = voice(v);
            if (ch == FX) {
                left += value * fx;
                right += value * fx;
            } else {
                int pan = (int)p->pan[ch] + (int)patch->pan;
                if (pan < 0) pan = 0;
                if (pan > 127) pan = 127;
                int cvol = ((int)p->volume[ch] * (int)p->expression[ch]) >> 7;
                value = ((value * cvol) >> 7) * song;
                left += (value * (128 - pan)) >> 6;
                right += (value * pan) >> 6;
            }
        }
        *out++ = soft_clip((left * 180) >> 15);
        *out++ = soft_clip((right * 180) >> 15);
    }
}
