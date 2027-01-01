#include <gameng/cards.h>
#include <string.h>

enum {
    TW = 608, TH = 384, FELT = 0x086845,
    COLS = 8, CELL = 8, HOME = 12,
    TOP = 92, HISTORY = 32
};

typedef struct {
    uint8_t cells[4];
    uint8_t foundation[4];
    uint8_t cards[52], count[COLS];
} freecell_state_t;

typedef struct {
    freecell_state_t state;
    freecell_state_t history[HISTORY];
    int selected, offset;
    struct { int x, y, dst, count; } flight;
} freecell_game_t;

static const gameng_phrase_t sfx_pick  = { 45,  67,  28, 0,  0, {74} };
static const gameng_phrase_t sfx_put   = { 45,  87,  32, 0, 17, {57} };
static const gameng_phrase_t sfx_found = {  8, 102,  90, 6,  0, {72, 79} };
static const gameng_phrase_t sfx_back  = { 45,  73,  36, 4,  0, {67, 60} };
static const gameng_phrase_t sfx_win   = {  8, 112, 160, 8,  0, {67, 72, 76, 79, 84} };

static int col_x(int i) { return TW * (2 * i + 1) / (2 * COLS) - GAMENG_CARD_W / 2; }
static int upper_x(int i) { return 12 + i * 72 + (i >= 4 ? 28 : 0); }

static int start_of(const freecell_state_t *s, int pile)
{
    int n = 0;
    for (int i = 0; i < pile; i++)
        n += s->count[i];
    return n;
}

static int last_idx(const freecell_state_t *s, int pile)
{
    return pile < COLS ? s->count[pile] - 1 : 0;
}

static int spacing(const freecell_state_t *s, int pile)
{
    return gameng_min(21, (TH - TOP - GAMENG_CARD_H - 5) / gameng_max(1, last_idx(s, pile)));
}

static int card_at(const freecell_state_t *s, int pile, int index)
{
    if (pile >= HOME)
        return s->foundation[pile - HOME];
    if (pile >= CELL)
        return s->cells[pile - CELL];
    return index < 0 || index >= s->count[pile] ? 0 : s->cards[start_of(s, pile) + index];
}

static int pile_x(int pile)
{
    return pile < COLS ? col_x(pile) : upper_x(pile - CELL);
}

static void push_card(freecell_state_t *s, int pile, uint8_t card)
{
    if (pile >= HOME) {
        s->foundation[pile - HOME] = card;
    } else if (pile >= CELL) {
        s->cells[pile - CELL] = card;
    } else {
        int end = start_of(s, pile + 1);
        memmove(s->cards + end + 1, s->cards + end, (size_t)(start_of(s, COLS) - end));
        s->cards[end] = card;
        s->count[pile]++;
    }
}

static void remove_run(freecell_state_t *s, int pile, int n)
{
    if (pile >= HOME) {
        uint8_t *card = &s->foundation[pile - HOME];
        *card = gameng_card_rank(*card) == 1 ? 0 : (uint8_t)(*card - 1);
    } else if (pile >= CELL) {
        s->cells[pile - CELL] = 0;
    } else {
        int end = start_of(s, pile + 1);
        memmove(s->cards + end - n, s->cards + end, (size_t)(start_of(s, COLS) - end));
        s->count[pile] -= (uint8_t)n;
    }
}

static bool freecell_ordered(const freecell_state_t *s, int pile, int first)
{
    if (first < 0 || !card_at(s, pile, first))
        return false;
    if (pile >= COLS)
        return true;
    for (int i = first; i < last_idx(s, pile); i++) {
        int a = card_at(s, pile, i), b = card_at(s, pile, i + 1);
        if (gameng_card_rank(a) != gameng_card_rank(b) + 1 ||
            gameng_card_red(a) == gameng_card_red(b))
            return false;
    }
    return true;
}

static void check_win(gameng_t *eng, const freecell_state_t *s)
{
    for (int i = 0; i < 4; i++)
        if (!s->foundation[i] || gameng_card_rank(s->foundation[i]) != 13)
            return;
    gameng_set_result(eng, "All cards cleared!  F2 for another deal");
}

static bool freecell_transfer(gameng_t *eng, freecell_game_t *f, int src, int first, int dst)
{
    freecell_state_t *s = &f->state;
    if (src == dst || !freecell_ordered(s, src, first))
        return false;
    int n = last_idx(s, src) - first + 1;
    int card = card_at(s, src, first), top = card_at(s, dst, last_idx(s, dst));
    if (dst >= HOME) {
        if (n != 1 || gameng_card_suit(card) != dst - HOME ||
            gameng_card_rank(card) != (top ? gameng_card_rank(top) + 1 : 1))
            return false;
    } else if (dst >= CELL) {
        if (top || n != 1)
            return false;
    } else {
        if (top && (gameng_card_rank(top) != gameng_card_rank(card) + 1 ||
                    gameng_card_red(top) == gameng_card_red(card)))
            return false;
        /* The destination is not available as temporary storage. */
        int limit = 1;
        for (int i = 0; i < 4; i++)
            limit += !s->cells[i];
        for (int i = 0; i < COLS; i++)
            if (i != dst && !s->count[i])
                limit *= 2;
        if (n > limit)
            return false;
    }
    uint8_t run[13];
    for (int i = 0; i < n; i++)
        run[i] = (uint8_t)card_at(s, src, first + i);
    f->flight.x = pile_x(src);
    f->flight.y = src < COLS ? TOP + spacing(s, src) * first : 9;
    f->flight.dst = dst;
    f->flight.count = n;
    gameng_undo_push(eng);
    remove_run(s, src, n);
    for (int i = 0; i < n; i++)
        push_card(s, dst, run[i]);
    f->selected = -1;
    check_win(eng, s);
    gameng_sfx_phrase(eng, eng->result ? &sfx_win : dst >= HOME ? &sfx_found : &sfx_put);
    gameng_animate(eng, 5);
    return true;
}

static void freecell_init(gameng_t *eng, void *user, int option)
{
    (void)option;
    freecell_game_t *f = (freecell_game_t *)user;
    memset(&f->state, 0, sizeof(f->state));
    f->selected = -1;
    f->offset = 0;
    uint8_t deck[52];
    for (int i = 0; i < 52; i++)
        deck[i] = (uint8_t)(1 + i);
    gameng_shuffle(eng, deck, 52);
    int left = 52;
    for (int i = 0; i < COLS; i++) {
        int n = 6 + (i < 4);
        for (int j = 0; j < n; j++)
            push_card(&f->state, i, deck[--left]);
    }
    gameng_undo_attach(eng, &f->state, sizeof(f->state), f->history, HISTORY);
}

static int locate(const freecell_state_t *s, int x, int y, int *index)
{
    *index = 0;
    for (int i = 0; i < 8; i++)
        if (gameng_inside(x, y, upper_x(i), 9, GAMENG_CARD_W, GAMENG_CARD_H))
            return CELL + i;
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

static void freecell_click(gameng_t *eng, void *user, int x, int y, unsigned buttons)
{
    freecell_game_t *f = (freecell_game_t *)user;
    int index, pile = locate(&f->state, x, y, &index);
    gameng_set_status(eng, NULL);
    if (pile < 0) {
        f->selected = -1;
        return;
    }
    if (buttons & GAMENG_MOUSE_RIGHT) {
        f->selected = -1;
        int card = card_at(&f->state, pile, last_idx(&f->state, pile));
        if (card && !freecell_transfer(eng, f, pile, last_idx(&f->state, pile),
                                       HOME + gameng_card_suit(card)))
            gameng_set_status(eng, "That card cannot go to its foundation yet.");
        return;
    }
    if (f->selected >= 0) {
        if (freecell_transfer(eng, f, f->selected, f->offset, pile))
            return;
        if (f->selected == pile && f->offset == index) {
            f->selected = -1;
            return;
        }
        gameng_set_status(eng, "Cannot move there. Select another card or destination.");
    }
    if (freecell_ordered(&f->state, pile, index)) {
        f->selected = pile;
        f->offset = index;
        gameng_sfx_phrase(eng, &sfx_pick);
    }
}

static void freecell_key(gameng_t *eng, void *user, unsigned key, unsigned mods)
{
    (void)mods;
    freecell_game_t *f = (freecell_game_t *)user;
    if (key == CIEL_KEY_ESCAPE) {
        f->selected = -1;
        gameng_set_status(eng, NULL);
    }
}

static void freecell_undo(gameng_t *eng, void *user)
{
    freecell_game_t *f = (freecell_game_t *)user;
    f->selected = -1;
    gameng_sfx_phrase(eng, &sfx_back);
}

static void freecell_draw(gameng_t *eng, gameng_gfx_t *g, void *user)
{
    freecell_game_t *f = (freecell_game_t *)user;
    const freecell_state_t *s = &f->state;
    int anim = gameng_anim_frames(eng);
    int dst = anim ? f->flight.dst : -1;

    for (int i = 0; i < 8; i++) {
        int card = card_at(s, CELL + i, 0);
        if (dst == CELL + i)
            card = i >= 4 && card && gameng_card_rank(card) > 1 ? card - 1 : 0;
        gameng_card_draw(g, upper_x(i), 9, card, f->selected == CELL + i);
        if (i >= 4 && !card)
            gameng_card_pip(g, upper_x(i) + 15, 34, i - 4, 2, 0x64ae83);
    }

    for (int i = 0; i < COLS; i++) {
        int x = col_x(i), step = spacing(s, i);
        int n = s->count[i] - (dst == i ? f->flight.count : 0);
        if (!n)
            gameng_card_draw(g, x, TOP, 0, false);
        for (int j = 0; j < n; j++)
            gameng_card_draw(g, x, TOP + j * step, card_at(s, i, j),
                             f->selected == i && j >= f->offset);
    }

    if (anim && dst >= 0) {
        int first = last_idx(s, dst) - f->flight.count + 1;
        int step = dst < COLS ? spacing(s, dst) : 0;
        int x = gameng_anim_slide(eng, f->flight.x, pile_x(dst));
        int y = gameng_anim_slide(eng, f->flight.y, step ? TOP + first * step : 9);
        for (int j = 0; j < f->flight.count; j++)
            gameng_card_draw(g, x, y + j * step, card_at(s, dst, first + j), false);
    }
}

static const gameng_config_t freecell_config = {
    .title = "FreeCell",
    .tip = "Use the four cells. Right-click: send to foundation",
    .rules = {
        "Stack down in alternating colors. Park one card",
        "in each free cell. Empty columns and cells let",
        "you move longer runs. Build up by suit from Ace."
    },
    .width = TW,
    .height = TH,
    .background = FELT,
    .vsync = true,
    .enable_undo = true,
    .enable_drag = true,
    .on_init = freecell_init,
    .on_draw = freecell_draw,
    .on_click = freecell_click,
    .on_key = freecell_key,
    .on_undo = freecell_undo,
};

#ifndef GAMENG_TEST_NO_MAIN
int main(void)
{
    static freecell_game_t state;
    return gameng_run(&freecell_config, &state);
}
#endif
