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
#elif defined(TEST_prism)
#include "prism/main.c"
static checkpoint_t disk;
static bool exists;
int ciel_path(unsigned kind, const char *relative, char *out, unsigned capacity)
{
    assert(kind == CIEL_APP_DATA && capacity > strlen(relative));
    strcpy(out, relative);
    return 0;
}
int ciel_open(const char *name) { assert(!strcmp(name, "campaign")); return exists ? 4 : CIEL_ERR_NOT_FOUND; }
int ciel_close(int fd) { assert(fd == 4); return 0; }
int ciel_read(int fd, void *buf, unsigned n)
{
    assert(fd == 4 && n == sizeof(disk));
    memcpy(buf, &disk, n);
    return n;
}
int ciel_replace_file(const char *name, int expected, const void *buf, unsigned n)
{
    assert(!strcmp(name, "campaign") && expected == (exists ? 4 : -1) && n == sizeof(disk));
    memcpy(&disk, buf, n);
    exists = true;
    return 0;
}

static void last_brick(void)
{
    memset(bricks, 0, sizeof(bricks));
    remaining = bricks[0][0] = 1;
    game_key(' ');
    x = 22;
    y = 43;
    game_step();
}

static void miss(void)
{
    game_key(' ');
    x = 12;
    y = H+R;
    vy = 4;
    game_step();
}

static void test(void)
{
    game_reset();
    assert(!campaign.resume);
    int distance = 0;
    for (int i = 1; i <= 3; i++) {
        begin(i);
        game_key(' ');
        int from = y;
        for (int j = 0; j < 10; j++)
            game_step();
        assert(from-y > distance);
        distance = from-y;
    }
    begin(2);
    motion = 1;
    game_key(CIEL_KEY_RIGHT);
    for (int i = 0; i < 8; i++) {
        int pos = paddle;
        game_step();
        assert(paddle > pos && paddle-pos < 15 && paddle == x);
    }
    motion = 0;
    int pos = paddle;
    game_step();
    assert(paddle == pos);
    game_pointer(W/2, W, false);
    assert(paddle == W/2);
    game_key(' ');
    for (int i = 0; i < 60 && !score; i++)
        game_step();
    assert(score && lives == 3 && drops[0].kind);
    int total = remaining;
    save();
    memset(bricks, 0, sizeof(bricks));
    game_reset();
    assert(campaign.resume);
    begin(0);
    assert(remaining == total && score && serve && difficulty == 1);
    for (int i = WIDE; i <= BARRIER; i++) {
        drops[0] = (drop_t){i, paddle, PAD-7};
        bonuses();
        assert(!drops[0].kind);
    }
    game_key(' ');
    assert(width > normal_width() && slow && lives == 4 && barrier);
    y = H-11;
    vy = 4;
    game_step();
    assert(vy < 0 && !barrier && lives == 4);
    begin(1);
    last_brick();
    assert(level == 2 && serve && disk.stage == 2 && disk.points == score);
    unsigned base = score;
    for (int attempt = RETRIES; attempt > 0; attempt--) {
        score += 123;
        for (int i = 0; i < 3; i++)
            miss();
        assert(state == PLAYING && level == 2 && retries == attempt-1 && lives == 3);
        assert(score == base);
        game_reset();
        begin(0);
        assert(difficulty == 0 && level == 2 && retries == attempt-1);
    }
    for (int i = 0; i < 3; i++)
        miss();
    assert(state == LOST && !valid(&disk));
    state = PLAYING;
    begin(3);
    assert(!score && level == 1);
    for (int i = 0; i < STAGES; i++)
        last_brick();
    assert(state == WON && !valid(&disk));
    /* A bad on-disk difficulty or colour must not index outside a table. */
    disk = (checkpoint_t){1, 1, 0, 0, 3, 3, 2, {{1}}};
    game_reset();
    assert(!campaign.resume);
    disk.difficulty = 1;
    disk.field[0][0] = 7;
    game_reset();
    assert(!campaign.resume);
}
#elif defined(TEST_floe)
#include "floe/main.c"
static void landing(void)
{
    game_reset();
    for (int ms = 0; ms < 1100; ms += TICK_MS)
        game_step();
    assert(y == 0);
    game_step();
    assert(y == 1);
    motion = -1;
    game_key(CIEL_KEY_LEFT);
    down = true;
    game_key(CIEL_KEY_DOWN);
    while (fits(&piece, x, y+1))
        game_step();
    game_step();
    assert(y > 0);
    game_step();
    assert(!y && x == W/2);
    for (int i = 0; i < 8; i++)
        game_step();
    assert(!y && x == W/2);

    /* A hard drop should not swallow a fresh turn or move on the same tick. */
    next = shapes[2];
    game_key(' ');
    game_key(CIEL_KEY_RIGHT);
    game_key(CIEL_KEY_UP);
    assert(x == W/2+1 && turned);
    game_key(CIEL_KEY_DOWN);
    assert(y == 2);
    while (fits(&piece, x, y+1))
        y++;
    game_key(CIEL_KEY_DOWN);
    assert(!y && x == W/2);
    score = 0;
}

static void test(void)
{
    landing();
    game_reset();
    unsigned seen = 0;
    for (int i = 0; i < SHAPES; i++) {
        seen |= 1u << (piece.color-1);
        for (int angle = 0; angle < 4; angle++) {
            game_key(CIEL_KEY_UP);
            assert(fits(&piece, x, y));
            for (int a = 0; a < BLOCKS; a++)
                for (int b = 0; b < a; b++)
                    assert(piece.cell[a].x != piece.cell[b].x || piece.cell[a].y != piece.cell[b].y);
        }
        spawn();
    }
    assert(seen == (1u << SHAPES)-1);
    /* Rotate a bar flush against the floor, then back against the wall. */
    piece = shapes[0];
    y = H-1;
    game_key(CIEL_KEY_UP);
    assert(y == H-3 && fits(&piece, x, y));
    x = 0;
    game_key('z');
    assert(x == 1 && fits(&piece, x, y));
    assert(!memcmp(piece.cell, shapes[0].cell, sizeof(piece.cell)));
    game_reset();
    /* A full row should move a floating cell exactly one row. */
    ice[5*W+6] = 3;
    for (int i = 0; i < W; i++)
        ice[CELLS-W+i] = i%3+1;
    ice[CELLS-2*W] = 5;
    assert(melt() == 1 && ice[CELLS-W] == 5 && ice[6*W+6] == 3);
    for (int i = 0; i < 5; i++)
        ice[CELLS-W+i] = 4;
    assert(melt() == 0 && ice[CELLS-W] == 4);
    game_reset();
    while (fits(&piece, x, y+1))
        y++;
    for (int i = 0; i < LOCK_TICKS-1; i++)
        game_step();
    game_key(CIEL_KEY_LEFT);
    assert(x == W/2-1 && !score);
    for (int i = 0; i < LOCK_TICKS; i++)
        game_step();
    assert(!y && ice[CELLS-W+W/2-1]);
    game_reset();
    unsigned old = tint(0);
    int delay = interval();
    for (int n = 0; n < ROW_TARGET/2; n++) {
        memset(ice+CELLS-2*W, 1, 2*W);
        for (int j = H-2; j < H; j++)
            ice[j*W+x] = ice[j*W+x+1] = 0;
        piece = shapes[1];
        y = H-2;
        lock();
        assert(lines == (n+1)*2 && combo == n+1 && last_bonus == 300u+60u*n);
    }
    assert(level == 2 && score && tint(0) != old && interval() < delay);
    /* Rotate an upright fork into a pocket under an overhang. */
    piece = shapes[2];
    y = H-2;
    game_key('z');
    ice[(y-1)*W+x-1] = 1;
    ice[y*W+x-2] = ice[y*W+x+2] = 2;
    game_key(CIEL_KEY_UP);
    game_key(' ');
    assert(!strcmp(last_move, "Ice twist") && last_bonus == 300);
    /* An ordinary spin with free space on either side earns no twist. */
    game_reset();
    piece = shapes[2];
    y = H-2;
    game_key(CIEL_KEY_UP);
    game_key(' ');
    assert(!last_bonus && !combo);
    next = shapes[1];
    ice[W/2] = 3;
    spawn();
    assert(state == LOST);
}
#endif

int main(void)
{
    test();
    printf("%s rules: OK\n", game.name);
}
