#include <gameng/cards.h>
#include <string.h>

enum {
    TW = 608, TH = 384, FELT = 0x086845, LINEN = 0xfff8da,
    COLS = 7, HOME = 7, WASTE = 11, STOCK = 12,
    TOP = 92, HISTORY = 32
};

typedef struct {
    uint8_t deck[52], stock;
    uint8_t waste[24], discarded;
    uint8_t foundation[4];
    uint8_t cards[52], count[COLS], hidden[COLS];
} klondike_state_t;

typedef struct {
    klondike_state_t state;
    klondike_state_t history[HISTORY];
    int selected, offset;
    struct { int x, y, dst, count; } flight;
} klondike_game_t;

static const gameng_phrase_t sfx_pick    = { 45,  67,  28, 0,  0, {74} };
static const gameng_phrase_t sfx_put     = { 45,  87,  32, 0, 17, {57} };
static const gameng_phrase_t sfx_draw    = { 45,  74,  34, 0, 26, {64} };
static const gameng_phrase_t sfx_found   = {  8, 102,  90, 6,  0, {72, 79} };
static const gameng_phrase_t sfx_shuffle = { 12,  65,  32, 3, 34, {65, 60, 62, 57} };
static const gameng_phrase_t sfx_back    = { 45,  73,  36, 4,  0, {67, 60} };
static const gameng_phrase_t sfx_win     = {  8, 112, 160, 8,  0, {67, 72, 76, 79, 84} };

static int col_x(int i) { return TW * (2 * i + 1) / (2 * COLS) - GAMENG_CARD_W / 2; }
static int upper_x(int i) { return 12 + i * 72 + (i >= 4 ? 28 : 0); }

static int start_of(const klondike_state_t *s, int pile)
{
    int n = 0;
    for (int i = 0; i < pile; i++)
        n += s->count[i];
    return n;
}

static int last_idx(const klondike_state_t *s, int pile)
{
    return pile < COLS ? s->count[pile] - 1 : 0;
}

static int spacing(const klondike_state_t *s, int pile)
{
    return gameng_min(21, (TH - TOP - GAMENG_CARD_H - 5) / gameng_max(1, last_idx(s, pile)));
}

static int card_at(const klondike_state_t *s, int pile, int index)
{
    if (pile == WASTE)
        return s->discarded ? s->waste[s->discarded - 1] : 0;
    if (pile >= HOME && pile < HOME + 4)
        return s->foundation[pile - HOME];
    return index < 0 || index >= s->count[pile] ? 0 : s->cards[start_of(s, pile) + index];
}

static int pile_x(int pile)
{
    if (pile == STOCK) return upper_x(0);
    if (pile == WASTE) return upper_x(1);
    return pile < COLS ? col_x(pile) : upper_x(4 + pile - HOME);
}

static void fly(klondike_game_t *k, int src, int first, int dst, int n)
{
    k->flight.x = pile_x(src);
    k->flight.y = src < COLS ? TOP + spacing(&k->state, src) * first : 9;
    k->flight.dst = dst;
    k->flight.count = n;
}

static void push_card(klondike_state_t *s, int pile, uint8_t card)
{
    if (pile >= HOME) {
        s->foundation[pile - HOME] = card;
    } else {
        int end = start_of(s, pile + 1);
        memmove(s->cards + end + 1, s->cards + end, (size_t)(start_of(s, COLS) - end));
        s->cards[end] = card;
        s->count[pile]++;
    }
}

static void remove_run(klondike_state_t *s, int pile, int n)
{
    if (pile == WASTE) {
        s->discarded--;
    } else if (pile >= HOME) {
        uint8_t *card = &s->foundation[pile - HOME];
        *card = gameng_card_rank(*card) == 1 ? 0 : (uint8_t)(*card - 1);
    } else {
        int end = start_of(s, pile + 1);
        memmove(s->cards + end - n, s->cards + end, (size_t)(start_of(s, COLS) - end));
        s->count[pile] -= (uint8_t)n;
        if (s->count[pile] && s->count[pile] == s->hidden[pile])
            s->hidden[pile]--;
    }
}

static bool klondike_ordered(const klondike_state_t *s, int pile, int first)
{
    if (first < 0 || !card_at(s, pile, first))
        return false;
    if (pile >= COLS)
        return true;
    if (first < s->hidden[pile])
        return false;
    for (int i = first; i < last_idx(s, pile); i++) {
        int a = card_at(s, pile, i), b = card_at(s, pile, i + 1);
        if (gameng_card_rank(a) != gameng_card_rank(b) + 1 ||
            gameng_card_red(a) == gameng_card_red(b))
            return false;
    }
    return true;
}

static void check_win(gameng_t *eng, const klondike_state_t *s)
{
    for (int i = 0; i < 4; i++)
        if (!s->foundation[i] || gameng_card_rank(s->foundation[i]) != 13)
            return;
    gameng_set_result(eng, "All cards cleared!  F2 for another deal");
}

static bool klondike_transfer(gameng_t *eng, klondike_game_t *k, int src, int first, int dst)
{
    klondike_state_t *s = &k->state;
    if (src == dst || !klondike_ordered(s, src, first) || dst == WASTE || dst == STOCK)
        return false;
    int n = last_idx(s, src) - first + 1;
    int card = card_at(s, src, first), top = card_at(s, dst, last_idx(s, dst));
    if (dst >= HOME) {
        if (n != 1 || gameng_card_suit(card) != dst - HOME ||
            gameng_card_rank(card) != (top ? gameng_card_rank(top) + 1 : 1))
            return false;
    } else {
        if (top && (gameng_card_rank(top) != gameng_card_rank(card) + 1 ||
                    gameng_card_red(top) == gameng_card_red(card)))
            return false;
        if (!top && gameng_card_rank(card) != 13)
            return false;
    }
    uint8_t run[13];
    for (int i = 0; i < n; i++)
        run[i] = (uint8_t)card_at(s, src, first + i);
    fly(k, src, first, dst, n);
    gameng_undo_push(eng);
    remove_run(s, src, n);
    for (int i = 0; i < n; i++)
        push_card(s, dst, run[i]);
    k->selected = -1;
    check_win(eng, s);
    gameng_sfx_phrase(eng, eng->result ? &sfx_win : dst >= HOME ? &sfx_found : &sfx_put);
    gameng_animate(eng, 5);
    return true;
}

static void klondike_draw_stock(gameng_t *eng, klondike_game_t *k)
{
    klondike_state_t *s = &k->state;
    if (!s->stock && !s->discarded)
        return;
    gameng_undo_push(eng);
    k->selected = -1;
    if (s->stock) {
        fly(k, STOCK, 0, WASTE, 1);
        s->waste[s->discarded++] = s->deck[--s->stock];
        gameng_sfx_phrase(eng, &sfx_draw);
        gameng_animate(eng, 5);
    } else {
        while (s->discarded)
            s->deck[s->stock++] = s->waste[--s->discarded];
        gameng_sfx_phrase(eng, &sfx_shuffle);
    }
}

static void klondike_init(gameng_t *eng, void *user, int option)
{
    (void)option;
    klondike_game_t *k = (klondike_game_t *)user;
    memset(&k->state, 0, sizeof(k->state));
    k->selected = -1;
    k->offset = 0;
    k->state.stock = 52;
    for (int i = 0; i < 52; i++)
        k->state.deck[i] = (uint8_t)(1 + i);
    gameng_shuffle(eng, k->state.deck, 52);
    for (int i = 0; i < COLS; i++) {
        for (int j = 0; j < i + 1; j++)
            push_card(&k->state, i, k->state.deck[--k->state.stock]);
        k->state.hidden[i] = (uint8_t)i;
    }
    gameng_undo_attach(eng, &k->state, sizeof(k->state), k->history, HISTORY);
}

static int locate(const klondike_state_t *s, int x, int y, int *index)
{
    *index = 0;
    if (gameng_inside(x, y, upper_x(0), 9, GAMENG_CARD_W, GAMENG_CARD_H))
        return STOCK;
    if (gameng_inside(x, y, upper_x(1), 9, GAMENG_CARD_W, GAMENG_CARD_H))
        return WASTE;
    for (int i = 0; i < 4; i++)
        if (gameng_inside(x, y, upper_x(4 + i), 9, GAMENG_CARD_W, GAMENG_CARD_H))
            return HOME + i;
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

static void klondike_click(gameng_t *eng, void *user, int x, int y, unsigned buttons)
{
    klondike_game_t *k = (klondike_game_t *)user;
    int index, pile = locate(&k->state, x, y, &index);
    gameng_set_status(eng, NULL);
    if (pile < 0 || pile == STOCK) {
        k->selected = -1;
        if (pile == STOCK)
            klondike_draw_stock(eng, k);
        return;
    }
    if (buttons & GAMENG_MOUSE_RIGHT) {
        k->selected = -1;
        int card = card_at(&k->state, pile, last_idx(&k->state, pile));
        if (card && !klondike_transfer(eng, k, pile, last_idx(&k->state, pile),
                                       HOME + gameng_card_suit(card)))
            gameng_set_status(eng, "That card cannot go to its foundation yet.");
        return;
    }
    if (k->selected >= 0) {
        if (klondike_transfer(eng, k, k->selected, k->offset, pile))
            return;
        if (k->selected == pile && k->offset == index) {
            k->selected = -1;
            return;
        }
        gameng_set_status(eng, "Cannot move there. Select another card or destination.");
    }
    if (klondike_ordered(&k->state, pile, index)) {
        k->selected = pile;
        k->offset = index;
        gameng_sfx_phrase(eng, &sfx_pick);
    }
}

static void klondike_key(gameng_t *eng, void *user, unsigned key, unsigned mods)
{
    (void)mods;
    klondike_game_t *k = (klondike_game_t *)user;
    if (key == CIEL_KEY_ESCAPE) {
        k->selected = -1;
        gameng_set_status(eng, NULL);
    }
}

static void klondike_undo(gameng_t *eng, void *user)
{
    klondike_game_t *k = (klondike_game_t *)user;
    k->selected = -1;
    gameng_sfx_phrase(eng, &sfx_back);
}

static void klondike_draw(gameng_t *eng, gameng_gfx_t *g, void *user)
{
    klondike_game_t *k = (klondike_game_t *)user;
    const klondike_state_t *s = &k->state;
    int anim = gameng_anim_frames(eng);
    int dst = anim ? k->flight.dst : -1;

    gameng_card_draw(g, upper_x(0), 9, s->stock ? -1 : 0, false);
    if (!s->stock)
        gameng_text(g, 15, 36, "Again", LINEN);

    int waste = dst == WASTE ? (s->discarded > 1 ? s->waste[s->discarded - 2] : 0)
                             : card_at(s, WASTE, 0);
    gameng_card_draw(g, upper_x(1), 9, waste, k->selected == WASTE);

    for (int i = 0; i < 4; i++) {
        int card = s->foundation[i];
        if (dst == HOME + i)
            card = card && gameng_card_rank(card) > 1 ? card - 1 : 0;
        gameng_card_draw(g, upper_x(4 + i), 9, card, k->selected == HOME + i);
        if (!card)
            gameng_card_pip(g, upper_x(4 + i) + 15, 34, i, 2, 0x64ae83);
    }

    for (int i = 0; i < COLS; i++) {
        int x = col_x(i), step = spacing(s, i);
        int n = s->count[i] - (dst == i ? k->flight.count : 0);
        if (!n)
            gameng_card_draw(g, x, TOP, 0, false);
        for (int j = 0; j < n; j++)
            gameng_card_draw(g, x, TOP + j * step,
                             j < s->hidden[i] ? -1 : card_at(s, i, j),
                             k->selected == i && j >= k->offset);
    }

    if (anim && dst >= 0) {
        int first = last_idx(s, dst) - k->flight.count + 1;
        int step = dst < COLS ? spacing(s, dst) : 0;
        int x = gameng_anim_slide(eng, k->flight.x, pile_x(dst));
        int y = gameng_anim_slide(eng, k->flight.y, step ? TOP + first * step : 9);
        for (int j = 0; j < k->flight.count; j++)
            gameng_card_draw(g, x, y + j * step, card_at(s, dst, first + j), false);
    }
}

static const gameng_config_t klondike_config = {
    .title = "Klondike",
    .tip = "Click or drag cards. Right-click: send to foundation",
    .rules = {
        "Stack downward, alternating red and black.",
        "Kings start columns. Build up by suit from Ace.",
        "Click the stock to draw one or recycle the waste."
    },
    .width = TW,
    .height = TH,
    .background = FELT,
    .vsync = true,
    .enable_undo = true,
    .enable_drag = true,
    .on_init = klondike_init,
    .on_draw = klondike_draw,
    .on_click = klondike_click,
    .on_key = klondike_key,
    .on_undo = klondike_undo,
};

#ifndef GAMENG_TEST_NO_MAIN
int main(void)
{
    static klondike_game_t state;
    return gameng_run(&klondike_config, &state);
}
#endif
