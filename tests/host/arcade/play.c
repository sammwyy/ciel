#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "arcade.h"

unsigned score, level = 1, state = PLAYING;
char status[40];
static int motion;
static bool down;
int horizontal(void) { return motion; }
bool lowering(void) { return down; }
void clear_motion(void) { motion = 0; down = false; }
void cue(enum cue effect) { (void)effect; }
unsigned roll(unsigned limit) { return 2 % limit; }
void damage(int x, int y, int w, int h) { (void)x; (void)y; (void)w; (void)h; }
void sound(unsigned patch, unsigned key, unsigned ms) { (void)patch; (void)key; (void)ms; }
void ciel_u32(char out[11], uint32_t value) { snprintf(out, 11, "%u", value); }

/* Exercise collisions and winning positions without adding special test
 * commands to the installed games. Unused drawing functions are discarded. */
#if defined(TEST_snake)
#include "snake/main.c"
static void test(void)
{
    game_reset();
    game_key(CIEL_KEY_LEFT);
    for (int i = 0; i < 58; i++)
        game_step();
    assert(score == 10 && length == 10 && !occupied(apple, length));
    for (int i = 0; i < 56; i++)
        game_step();
    assert(state == LOST);
    state = PLAYING;
    game_reset();
    game_key('s');
    game_key('a');
    for (int i = 0; i < 18; i++)
        game_step();
    game_key('w');
    for (int i = 0; i < 8; i++)
        game_step();
    assert(state == LOST);
}
#endif

int main(void)
{
    test();
    printf("%s rules: OK\n", game.name);
}
