#include <gameng.h>
#include <string.h>

enum { TW = 608, TH = 384, LINEN = 0xfff8da, INK = 0x181b27, HISTORY = 32 };

typedef struct {
    char map[12 * 10];
    int player;
    int pushes;
} boxes_state_t;

typedef struct {
    boxes_state_t state;
    boxes_state_t history[HISTORY];
    int stride;
    bool pushing;
} boxes_game_t;

static const gameng_phrase_t sfx_step  = { 12,  65,  25, 0,  0, {43} };
static const gameng_phrase_t sfx_shove = {116,  98,  82, 0, 26, {38} };
static const gameng_phrase_t sfx_dock  = { 12, 110,  85, 5,  0, {60, 67, 76} };
static const gameng_phrase_t sfx_back  = { 45,  73,  36, 4,  0, {67, 60} };
static const gameng_phrase_t sfx_win   = {  8, 112, 160, 8,  0, {67, 72, 76, 79, 84} };

/* # wall, . dock, $ crate, * delivered, @ player, + player on dock. */
static const char *const boxes_rooms[][10] = {
    {"########","#      #","# @ $ .#","#      #","#   $ .#","#      #","########"},
    {"#########","#  .  . #","#  $    #","# ### $ #","#   @   #","#########"},
    {"#########","#   #   #","# . $ @ #","#   # $ #","#   # . #","#########"},
    {"##########","#   .    #","#   $    #","#  $@$   #","# .    . #","#        #","##########"},
    {"##########","#  #     #","#  # . . #","#   $$   #","#   @ $  #","#  #   . #","#  #     #","##########"},
    {"##########","# .    . #","#   ##   #","#  $  $  #","#  # @#  #","#   $$   #","# .    . #","##########"},
    {"###########","#   #     #","# . #  .  #","#  $   $  #","#   ###   #","#   $@$   #","# . #   . #","#   #     #","###########"},
    {"###########","#    .    #","#  #   #  #","# . $ $ . #","#   $@$   #","#  # $ #  #","# .     . #","#         #","###########"}
};
enum { BOXES_ROOMS = (int)(sizeof(boxes_rooms) / sizeof(boxes_rooms[0])) };

static void boxes_init(gameng_t *eng, void *user, int option)
{
    boxes_game_t *b = (boxes_game_t *)user;
    memset(&b->state, 0, sizeof(b->state));
    memset(b->state.map, '~', sizeof(b->state.map));
    b->stride = 0;
    b->pushing = false;
    int room_idx = option >= 0 && option < BOXES_ROOMS ? option : 0;
    int h = 0;
    while (h < 10 && boxes_rooms[room_idx][h])
        h++;
    for (int i = 0; i < h; i++) {
        const char *line = boxes_rooms[room_idx][i];
        int n = (int)strlen(line);
        memcpy(b->state.map + ((10 - h) / 2 + i) * 12 + (12 - n) / 2, line, (size_t)n);
    }
    for (int i = 0; i < 120; i++)
        if (b->state.map[i] == '@')
            b->state.player = i;
    gameng_undo_attach(eng, &b->state, sizeof(b->state), b->history, HISTORY);
}

static void boxes_walk(gameng_t *eng, boxes_game_t *b, int step)
{
    char *a = b->state.map;
    int from = b->state.player, to = from + step, beyond = to + step;
    bool push = a[to] == '$' || a[to] == '*';
    if (a[to] == '#' || (push && a[beyond] != ' ' && a[beyond] != '.'))
        return;
    gameng_undo_push(eng);
    if (push) {
        a[beyond] = a[beyond] == '.' ? '*' : '$';
        b->state.pushes++;
    }
    a[from] = a[from] == '+' ? '.' : ' ';
    a[to] = a[to] == '.' || a[to] == '*' ? '+' : '@';
    b->state.player = to;
    b->stride = step;
    b->pushing = push;
    if (!memchr(a, '$', sizeof(b->state.map)))
        gameng_set_result(eng, eng->option == BOXES_ROOMS - 1
                                   ? "All rooms complete!"
                                   : "Delivered!  Enter for the next room");
    gameng_sfx_phrase(eng, eng->result ? &sfx_win : !push ? &sfx_step
                           : a[beyond] == '*' ? &sfx_dock : &sfx_shove);
    gameng_animate(eng, push ? 5 : 3);
}

static void boxes_undo(gameng_t *eng, void *user)
{
    (void)user;
    gameng_sfx_phrase(eng, &sfx_back);
}

static void floor_square(gameng_gfx_t *g, int x, int y, char ch)
{
    if (ch == '#') {
        for (int i = 0; i < 2; i++) {
            gameng_fill(g, x, y + 16 * i, 32, 16, 0x69758a);
            gameng_bevel(g, x, y + 16 * i, 32, 16, 0x98a7c0, 0x303848);
            gameng_fill(g, x + (i ? 9 : 24), y + 16 * i, 2, 16, 0x42495f);
        }
        return;
    }
    gameng_fill(g, x, y, 32, 32, 0xb4a78a);
    gameng_bevel(g, x, y, 32, 32, 0xc8bca2, 0x998b77);
    if (ch == '.' || ch == '+' || ch == '*') {
        gameng_disc(g, x + 16, y + 16, 12, 0x77481a);
        gameng_disc(g, x + 16, y + 16, 10, 0xffd644);
        gameng_disc(g, x + 16, y + 16, 6, 0x975d21);
    }
}

static void occupant(gameng_gfx_t *g, int x, int y, char ch)
{
    if (ch == '$' || ch == '*') {
        uint32_t edge = ch == '*' ? 0x93dc69 : 0xe9a74e;
        gameng_fill(g, x + 1, y + 1, 30, 30, ch == '*' ? 0x32703b : 0x92501f);
        for (int i = 5; i < 26; i++) {
            gameng_fill(g, x + i, y + i - 1, 2, 4, edge);
            gameng_fill(g, x + 30 - i, y + i - 1, 2, 4, edge);
        }
        for (int i = 2; i <= 4; i++)
            gameng_frame(g, x + i, y + i, 32 - i * 2, 32 - i * 2, edge);
        gameng_bevel(g, x + 1, y + 1, 30, 30, LINEN, 0x542f17);
    } else if (ch == '@' || ch == '+') {
        gameng_disc(g, x + 16, y + 21, 10, 0x173466);
        gameng_disc(g, x + 16, y + 20, 8, 0x3174c0);
        gameng_disc(g, x + 16, y + 13, 8, 0xffcd90);
        for (int i = 0; i < 2; i++) {
            gameng_fill(g, x + 12 + i * 7, y + 13, 2, 4, INK);
            gameng_fill(g, x + 6 + i * 12, y + 27, 8, 4, 0x442719);
        }
        gameng_disc(g, x + 16, y + 8, 7, 0xffb220);
        gameng_fill(g, x + 5, y + 8, 22, 4, 0xffdc39);
    }
}

static void boxes_key(gameng_t *eng, void *user, unsigned k, unsigned mods)
{
    (void)mods;
    boxes_game_t *b = (boxes_game_t *)user;
    if (k == CIEL_KEY_PAGEUP) {
        gameng_start(eng, (eng->option + BOXES_ROOMS - 1) % BOXES_ROOMS);
    } else if (k == CIEL_KEY_PAGEDOWN || (eng->result && k == CIEL_KEY_ENTER)) {
        gameng_start(eng, (eng->option + 1) % BOXES_ROOMS);
    } else if (!eng->result) {
        if (k == CIEL_KEY_LEFT || k == 'a') boxes_walk(eng, b, -1);
        if (k == CIEL_KEY_RIGHT || k == 'd') boxes_walk(eng, b, 1);
        if (k == CIEL_KEY_UP || k == 'w') boxes_walk(eng, b, -12);
        if (k == CIEL_KEY_DOWN || k == 's') boxes_walk(eng, b, 12);
    }
}

static void boxes_click(gameng_t *eng, void *user, int x, int y, unsigned buttons)
{
    (void)buttons;
    boxes_game_t *b = (boxes_game_t *)user;
    if (gameng_inside(x, y, 112, 32, 384, 320) && !eng->result) {
        int d = (y - 32) / 32 * 12 + (x - 112) / 32 - b->state.player;
        if (gameng_abs(d) == 1 || gameng_abs(d) == 12)
            boxes_walk(eng, b, d);
    }
}

static void boxes_draw(gameng_t *eng, gameng_gfx_t *g, void *user)
{
    boxes_game_t *b = (boxes_game_t *)user;
    for (int i = 0; i < 120; i++) {
        int x = 112 + (i % 12) * 32, y = 32 + (i / 12) * 32;
        if (b->state.map[i] != '~' && gameng_visible(g, x, y, 32, 32))
            floor_square(g, x, y, b->state.map[i]);
    }
    int anim = gameng_anim_frames(eng);
    for (int i = 0; i < 120; i++) {
        int x = 112 + (i % 12) * 32, y = 32 + (i / 12) * 32;
        if (anim && (i == b->state.player || (b->pushing && i == b->state.player + b->stride))) {
            x = gameng_anim_slide(eng, x - (b->stride % 12) * 32, x);
            y = gameng_anim_slide(eng, y - (b->stride / 12) * 32, y);
        }
        if (gameng_visible(g, x, y, 32, 32))
            occupant(g, x, y, b->state.map[i]);
    }
    gameng_text(g, 156, 359, "Room    / 8    Moves       Pushes", LINEN);
    gameng_number(g, 204, 359, eng->option + 1, LINEN);
    gameng_number(g, 327, 359, (int)eng->moves, LINEN);
    gameng_number(g, 433, 359, b->state.pushes, LINEN);
}

static const gameng_config_t boxes_config = {
    .title = "Boxshift",
    .tip = "Arrows: walk or push   U: undo   Page Up/Down: change room",
    .rules = {
        "Push each crate onto a round brass dock.",
        "You can push one crate at a time, never pull.",
        "Enter advances after a win. F2 resets the room."
    },
    .width = TW,
    .height = TH,
    .background = 0x252939,
    .vsync = true,
    .enable_undo = true,
    .on_init = boxes_init,
    .on_draw = boxes_draw,
    .on_click = boxes_click,
    .on_key = boxes_key,
    .on_undo = boxes_undo,
};

#ifndef GAMENG_TEST_NO_MAIN
int main(void)
{
    static boxes_game_t state;
    return gameng_run(&boxes_config, &state);
}
#endif
