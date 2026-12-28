#ifndef ARCADE_H
#define ARCADE_H

#include <ciel/widgets.h>

enum { READY, PLAYING, PAUSED, LOST, WON, TICK_MS = 25 };
typedef struct {
    const char *resume;
    void (*begin)(int choice);
    void (*save)(void);
} campaign_t;

typedef struct {
    const char *name, *track, *controls, *goal;
    int width, height;
    bool continuous;
    const campaign_t *campaign;
} game_t;

extern const game_t game;
extern unsigned score, level, state;
extern char status[40];

void game_reset(void);
void game_key(unsigned key);
void game_pointer(int x, int width, bool pressed);
bool game_step(void);
void game_paint(ciel_canvas_t *c, int x, int y, int w, int h);

unsigned roll(unsigned limit);
int horizontal(void);
bool lowering(void);
void clear_motion(void);
enum cue { TURN, LAND, CLEAR, CASCADE, SERVE, BOUNCE, BREAK, MISS, FINISH, VICTORY };
void cue(enum cue effect);
void effects_reset(void);
void effects_mix(int16_t *pcm, unsigned frames, unsigned gain);
void sound(unsigned patch, unsigned key, unsigned ms);
void damage(int x, int y, int w, int h);
void bevel(ciel_canvas_t *c, int x, int y, int w, int h, unsigned light, unsigned dark);
void sprite(ciel_canvas_t *c, int x, int y, int side, const char *rows,
            int n, const unsigned *palette, int rotation);
void sound_init(void);
void sound_start(bool restart);
void sound_stop(void);
bool sound_tick(void);
void sound_finish(bool won);
extern unsigned music, effects;
extern bool muted;

static inline int smaller(int a, int b) { return a < b ? a : b; }
static inline int larger(int a, int b) { return a > b ? a : b; }
static inline int bound(int v, int min, int max) { return smaller(larger(v, min), max); }

#endif
