#pragma once
#include <ciel/text.h>

enum { G_Other, G_CR, G_LF, G_Control, G_Extend, G_ZWJ, G_RI,
       G_Prepend, G_SpacingMark, G_L, G_V, G_T, G_LV, G_LVT };
enum { PICTURE = 16, CONSONANT = 32, EXTEND = 64, LINKER = 128 };

/* Shared by the UTF-8 cursor, the streaming terminal and the scalar SDK.
 * Return one for the first scalar of a new cluster. */
static inline int cluster_step(ciel_cluster_t *state, uint32_t cp, unsigned prop)
{
    unsigned prev = state->prev, g = prop & 15;
    if (cp - 0xac00 < 11172)
        g = (cp - 0xac00) % 28 ? G_LVT : G_LV;
    int join = prev == G_CR && g == G_LF;
    if (!(g >= G_CR && g <= G_Control) && !(prev >= G_CR && prev <= G_Control))
        join = (prev == G_L && (g == G_L || g == G_V || g == G_LV || g == G_LVT)) ||
               ((prev == G_LV || prev == G_V) && (g == G_V || g == G_T)) ||
               ((prev == G_LVT || prev == G_T) && g == G_T) ||
               g == G_Extend || g == G_ZWJ || g == G_SpacingMark || prev == G_Prepend ||
               (state->indic == 2 && (prop & CONSONANT)) ||
               (state->emoji == 2 && (prop & PICTURE)) || (state->regional && g == G_RI);
    int boundary = !state->started || !join;
    if (boundary)
        *state = (ciel_cluster_t){0};
    if (prop & CONSONANT)
        state->indic = 1;
    else if (state->indic && (prop & LINKER))
        state->indic = 2;
    else if (!(prop & EXTEND))
        state->indic = 0;
    if (prop & PICTURE)
        state->emoji = 1;
    else if (state->emoji == 1 && g == G_ZWJ)
        state->emoji = 2;
    else if (state->emoji != 1 || g != G_Extend)
        state->emoji = 0;
    state->regional = g == G_RI && !state->regional;
    state->prev = g;
    state->started = 1;
    return boundary;
}
