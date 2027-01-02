#define ARCADE_IMPL 1
#include "arcade.h"
#include <midi.h>

/* Leave all MIDI voices available for the score. Two short independent
 * sweeps give the contact sounds a hard attack and a distinct pitch bend. */
typedef struct {
    int start, end, ms, level, noise;
} sweep_t;
static const sweep_t sounds[] = {
    [TURN]    = { 780,  380,  43,  65,  5},
    [LAND]    = { 245,   48, 108, 112, 28},
    [CLEAR]   = { 415, 1650, 190,  90,  1},
    [CASCADE] = { 480, 2280, 280,  95,  2},
    [SERVE]   = { 270, 1060, 112,  86,  0},
    [BOUNCE]  = { 535,  135,  78, 110,  3},
    [BREAK]   = {2130,  620,  91,  80, 32},
    [MISS]    = { 490,   72, 280,  88,  0},
    [FINISH]  = { 290,   48, 510, 100,  8},
    [VICTORY] = { 320, 1920, 460, 100,  0}
};
typedef struct {
    int remaining, duration, pitch, glide, level, noise;
    uint32_t phase, seed;
} effect_t;
static effect_t voices[2];

void effects_reset(void)
{
    voices[0].remaining = voices[1].remaining = 0;
}

void cue(enum cue effect)
{
    const sweep_t *s = &sounds[effect];
    int frames = s->ms*MIDI_RATE/1000;
    unsigned slot = voices[0].remaining > voices[1].remaining;
    voices[slot] = (effect_t){
        .duration = frames, .remaining = frames, .pitch = s->start*65536,
        .glide = (s->end-s->start)*65536/frames, .level = s->level,
        .noise = s->noise, .seed = 83
    };
}

void effects_mix(int16_t *pcm, unsigned frames, unsigned gain)
{
    if (!voices[0].remaining && !voices[1].remaining)
        return;
    for (unsigned i = 0; i < frames; i++) {
        int mix = 0;
        for (unsigned j = 0; j < 2; j++) {
            effect_t *v = &voices[j];
            if (!v->remaining)
                continue;
            int age = v->duration-v->remaining;
            int envelope = smaller(age*8, 256*v->remaining/v->duration);
            v->phase += (uint32_t)v->pitch/MIDI_RATE;
            v->pitch += v->glide;
            v->seed = v->seed*1664525+1013904223;
            int t = (v->phase>>7)&511;
            int wave = (t < 256 ? t : 511-t)-128;
            int hiss = (int)(v->seed>>24)-128;
            mix += (wave*v->level+hiss*v->noise)*envelope/256;
            v->remaining--;
        }
        for (unsigned ch = 0; ch < 2; ch++)
            pcm[2*i+ch] = bound(pcm[2*i+ch]+mix*(int)gain/100, -32768, 32767);
    }
}
