#include <gameng/cards.h>
#include <string.h>

enum {
    TW = 608, TH = 384, FELT = 0x086845, LINEN = 0xfff8da,
    COLS = 10, STOCK = 10, TOP = 92, HISTORY = 32
};

typedef struct {
    uint8_t deck[104], stock;
    uint8_t runs;
    uint8_t cards[104], count[COLS], hidden[COLS];
} spider_state_t;

typedef struct {
    spider_state_t state;
    spider_state_t history[HISTORY];
    int selected, offset;
    struct { int x, y, dst, count; } flight;
} spider_game_t;

static const gameng_phrase_t sfx_pick  = { 45,  67,  28, 0,  0, {74} };
static const gameng_phrase_t sfx_put   = { 45,  87,  32, 0, 17, {57} };
static const gameng_phrase_t sfx_fan   = { 45,  64,  24, 3, 34, {55, 59, 62, 67} };
static const gameng_phrase_t sfx_found = {  8, 102,  90, 6,  0, {72, 79} };
static const gameng_phrase_t sfx_back  = { 45,  73,  36, 4,  0, {67, 60} };
static const gameng_phrase_t sfx_win   = {  8, 112, 160, 8,  0, {67, 72, 76, 79, 84} };

static int col_x(int i) { return TW * (2 * i + 1) / (2 * COLS) - GAMENG_CARD_W / 2; }

static int start_of(const spider_state_t *s, int pile)
{
    int n = 0;
    for (int i = 0; i < pile; i++)
        n += s->count[i];
    return n;
}

static int last_idx(const spider_state_t *s, int pile) { return s->count[pile] - 1; }

static int spacing(const spider_state_t *s, int pile)
{
    return gameng_min(21, (TH - TOP - GAMENG_CARD_H - 5) / gameng_max(1, last_idx(s, pile)));
}

static int card_at(const spider_state_t *s, int pile, int index)
{
    return index < 0 || index >= s->count[pile] ? 0 : s->cards[start_of(s, pile) + index];
}

static void push_card(spider_state_t *s, int pile, uint8_t card)
{
    int end = start_of(s, pile + 1);
    memmove(s->cards + end + 1, s->cards + end, (size_t)(start_of(s, COLS) - end));
    s->cards[end] = card;
    s->count[pile]++;
}

static void remove_run(spider_state_t *s, int pile, int n)
{
    int end = start_of(s, pile + 1);
    memmove(s->cards + end - n, s->cards + end, (size_t)(start_of(s, COLS) - end));
    s->count[pile] -= (uint8_t)n;
    if (s->count[pile] && s->count[pile] == s->hidden[pile])
        s->hidden[pile]--;
}

static bool spider_ordered(const spider_state_t *s, int pile, int first)
{
    if (first < 0 || first < s->hidden[pile] || !card_at(s, pile, first))
        return false;
    for (int i = first; i < last_idx(s, pile); i++) {
        int a = card_at(s, pile, i), b = card_at(s, pile, i + 1);
        if (gameng_card_rank(a) != gameng_card_rank(b) + 1 ||
            gameng_card_suit(a) != gameng_card_suit(b))
            return false;
    }
    return true;
}

static void spider_complete(gameng_t *eng, spider_state_t *s)
{
    for (int i = 0; i < COLS; i++)
        while (spider_ordered(s, i, last_idx(s, i) - 12)) {
            remove_run(s, i, 13);
            s->runs++;
        }
    if (s->runs >= 8)
        gameng_set_result(eng, "All cards cleared!  F2 for another deal");
}

static bool spider_transfer(gameng_t *eng, spider_game_t *g, int src, int first, int dst)
{
    spider_state_t *s = &g->state;
    if (src == dst || dst < 0 || dst >= COLS || !spider_ordered(s, src, first))
        return false;
    int n = last_idx(s, src) - first + 1;
    int card = card_at(s, src, first), top = card_at(s, dst, last_idx(s, dst));
    if (top && gameng_card_rank(top) != gameng_card_rank(card) + 1)
        return false;
    uint8_t run[13];
    for (int i = 0; i < n; i++)
        run[i] = (uint8_t)card_at(s, src, first + i);
    g->flight.x = col_x(src);
    g->flight.y = TOP + spacing(s, src) * first;
    g->flight.dst = dst;
    g->flight.count = n;
    gameng_undo_push(eng);
    int runs = s->runs;
    remove_run(s, src, n);
    for (int i = 0; i < n; i++)
        push_card(s, dst, run[i]);
    g->selected = -1;
    spider_complete(eng, s);
    bool finished = runs != s->runs;
    gameng_sfx_phrase(eng, eng->result ? &sfx_win : finished ? &sfx_found : &sfx_put);
    gameng_animate(eng, finished ? 0 : 5);
    return true;
}

static void spider_deal(gameng_t *eng, spider_game_t *g)
{
    spider_state_t *s = &g->state;
    if (!s->stock)
        return;
    for (int i = 0; i < COLS; i++)
        if (!s->count[i]) {
            gameng_set_status(eng, "Fill all columns before dealing.");
            return;
        }
    gameng_undo_push(eng);
    g->selected = -1;
    int runs = s->runs;
    for (int i = 0; i < COLS; i++)
        push_card(s, i, s->deck[--s->stock]);
    spider_complete(eng, s);
    g->flight.x = 12;
    g->flight.y = 9;
    g->flight.dst = STOCK;
    g->flight.count = 1;
    gameng_sfx_phrase(eng, eng->result ? &sfx_win : runs != s->runs ? &sfx_found : &sfx_fan);
    gameng_animate(eng, runs == s->runs ? 7 : 0);
}

static void spider_init(gameng_t *eng, void *user, int option)
{
    spider_game_t *g = (spider_game_t *)user;
    memset(&g->state, 0, sizeof(g->state));
    g->selected = -1;
    g->offset = 0;
    int suits = 1 << (option >= 0 && option <= 2 ? option : 0);
    g->state.stock = 104;
    for (int i = 0; i < 104; i++)
        g->state.deck[i] = (uint8_t)(1 + i % (suits * 13));
    gameng_shuffle(eng, g->state.deck, 104);
    for (int i = 0; i < COLS; i++) {
        int n = 5 + (i < 4);
        for (int j = 0; j < n; j++)
            push_card(&g->state, i, g->state.deck[--g->state.stock]);
        g->state.hidden[i] = (uint8_t)(n - 1);
    }
    gameng_undo_attach(eng, &g->state, sizeof(g->state), g->history, HISTORY);
}

static int locate(const spider_state_t *s, int x, int y, int *index)
{
    *index = 0;
    if (gameng_inside(x, y, 12, 9, GAMENG_CARD_W, GAMENG_CARD_H))
        return STOCK;
    for (int i = 0; i < COLS; i++) {
        int step = spacing(s, i);
        if (gameng_inside(x, y, col_x(i), TOP, GAMENG_CARD_W,
                          GAMENG_CARD_H + gameng_max(0, last_idx(s, i)) * step)) {
            *index = gameng_min(last_idx(s, i), (y - TOP) / step);
            return i;
        }
    }
    return -1;
}

static void spider_click(gameng_t *eng, void *user, int x, int y, unsigned buttons)
{
    (void)buttons;
    spider_game_t *g = (spider_game_t *)user;
    int index, pile = locate(&g->state, x, y, &index);
    gameng_set_status(eng, NULL);
    if (pile < 0 || pile == STOCK) {
        g->selected = -1;
        if (pile == STOCK)
            spider_deal(eng, g);
        return;
    }
    if (g->selected >= 0) {
        if (spider_transfer(eng, g, g->selected, g->offset, pile))
            return;
        if (g->selected == pile && g->offset == index) {
            g->selected = -1;
            return;
        }
        gameng_set_status(eng, "Cannot move there. Select another card or destination.");
    }
    if (spider_ordered(&g->state, pile, index)) {
        g->selected = pile;
        g->offset = index;
        gameng_sfx_phrase(eng, &sfx_pick);
    }
}

static void spider_key(gameng_t *eng, void *user, unsigned key, unsigned mods)
{
    (void)mods;
    spider_game_t *g = (spider_game_t *)user;
    if (key == CIEL_KEY_ESCAPE) {
        g->selected = -1;
        gameng_set_status(eng, NULL);
    }
}

static void spider_undo(gameng_t *eng, void *user)
{
    spider_game_t *g = (spider_game_t *)user;
    g->selected = -1;
    gameng_sfx_phrase(eng, &sfx_back);
}

static void spider_draw(gameng_t *eng, gameng_gfx_t *gfx, void *user)
{
    spider_game_t *g = (spider_game_t *)user;
    const spider_state_t *s = &g->state;
    int anim = gameng_anim_frames(eng);
    int dst = anim ? g->flight.dst : -1;
    bool fan = dst == STOCK;

    gameng_card_draw(gfx, 12, 9, s->stock ? -1 : 0, false);
    gameng_text(gfx, 80, 20, "Deals:", LINEN);
    gameng_number(gfx, 140, 20, s->stock / 10, LINEN);
    gameng_text(gfx, 80, 46, "Runs:", LINEN);
    gameng_number(gfx, 140, 46, s->runs, LINEN);
    for (int i = 0; i < s->runs; i++)
        gameng_card_draw(gfx, 210 + i * 47, 9, 13, false);

    for (int i = 0; i < COLS; i++) {
        int x = col_x(i), step = spacing(s, i);
        int n = s->count[i] - (fan || dst == i ? g->flight.count : 0);
        if (!n)
            gameng_card_draw(gfx, x, TOP, 0, false);
        for (int j = 0; j < n; j++)
            gameng_card_draw(gfx, x, TOP + j * step,
                             j < s->hidden[i] ? -1 : card_at(s, i, j),
                             g->selected == i && j >= g->offset);
    }

    if (anim && dst >= 0) {
        for (int i = 0; i < (fan ? COLS : 1); i++) {
            int pile = fan ? i : dst;
            int first = last_idx(s, pile) - g->flight.count + 1;
            int step = spacing(s, pile);
            int x = gameng_anim_slide(eng, g->flight.x, col_x(pile));
            int y = gameng_anim_slide(eng, g->flight.y, TOP + first * step);
            for (int j = 0; j < g->flight.count; j++)
                gameng_card_draw(gfx, x, y + j * step, card_at(s, pile, first + j), false);
        }
    }
}

static const gameng_config_t spider_config = {
    .title = "Spider",
    .tip = "Build ordered runs of one suit. Click stock to deal a row",
    .rules = {
        "Stack down by rank. Move runs of the same suit.",
        "King-to-Ace runs leave the table automatically.",
        "Fill empty columns before dealing another row."
    },
    .options = { "One suit", "Two suits", "Four suits" },
    .width = TW,
    .height = TH,
    .background = FELT,
    .vsync = true,
    .enable_undo = true,
    .enable_drag = true,
    .on_init = spider_init,
    .on_draw = spider_draw,
    .on_click = spider_click,
    .on_key = spider_key,
    .on_undo = spider_undo,
};

#ifndef GAMENG_TEST_NO_MAIN
int main(void)
{
    static spider_game_t state;
    return gameng_run(&spider_config, &state);
}
#endif
