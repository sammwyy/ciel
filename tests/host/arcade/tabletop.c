#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "table.h"

void ciel_canvas_fill(ciel_canvas_t *c, int x, int y, int w, int h, uint32_t color)
{
    (void)c; (void)x; (void)y; (void)w; (void)h; (void)color;
}
void ciel_canvas_frame(ciel_canvas_t *c, int x, int y, int w, int h, uint32_t color)
{
    (void)c; (void)x; (void)y; (void)w; (void)h; (void)color;
}
void ciel_canvas_text(ciel_canvas_t *c, int x, int y, int w, const char *s, uint32_t color)
{
    (void)c; (void)x; (void)y; (void)w; (void)s; (void)color;
}
void ciel_u32(char out[11], uint32_t value) { snprintf(out, 11, "%u", value); }

/* Link the rules normally supplied by separate application bundles. */
static board_t fixture;
#define board fixture
#define main tabletop_main
#include "table.c"
#undef main
#undef board
#define board minefield
#include "../minefield/main.c"
#undef board
#define board boxshift
#include "../boxshift/main.c"
#undef board
#define board tiles
#include "../mahjong/main.c"
#undef board
#define board chessboard
#include "../chess/main.c"
#undef board
#include "cards.c"

static void setup(int kind, int variant)
{
    mode = kind;
    fixture.init = kind == MINES ? mines_init : kind == BOXES ? boxes_init :
                   kind == TILES ? tiles_init : kind == CHESS ? chess_init : cards_init;
    start(variant);
}

static void mines(void)
{
    for (int size = 0; size < 3; size++) {
        setup(MINES, size);
        int n = field->w*field->h;
        dig(0, true);
        dig(0, false);
        assert(!field->opened);
        dig(0, true);
        dig(0, false);
        assert(field->grid[0] == OPEN && field->opened >= 4);
        int count = 0;
        for (int i = 0; i < n; i++) {
            if (field->grid[i]&MINE)
                count++;
            else if (!(field->grid[i]&OPEN))
                dig(i, false);
        }
        assert(count == field->count && field->opened == n-count && pos.result && field->hit < 0);
        reset();
        dig(0, false);
        int k = 0;
        while (!(field->grid[k]&MINE))
            k++;
        dig(k, false);
        assert(field->hit == k && pos.result);
    }
}

static void rooms_test(void)
{
    static const char *paths[ROOMS] = {
        "rrrllddrr", "rruurulllrdddlllluurrrurrddlulur", "dulll",
        "udluldrrrrurd", "rudlurdrurduuullldurrddldllurrrdru",
        "ullullddruurdrrrurrddluuldllddrrluurrddlldll",
        "drruuulllldlurrrrrdddllulluldrrrrrurd",
        "ullrrrrdrddlllluuruldddrruulurdddluuuululldduurrddlruullldddrrurddrdllruuuurrurrdduullddrluurrrdddllulddldrr"
    };
    for (int i = 0; i < ROOMS; i++) {
        setup(BOXES, i);
        for (const char *p = paths[i]; *p; p++)
            walk(*p == 'l' ? -1 : *p == 'r' ? 1 : *p == 'u' ? -12 : 12);
        assert(pos.result && room->pushes);
        action(&ui, UNDO, NULL);
        assert(!pos.result);
    }
}

static void mahjong(void)
{
    setup(TILES, 0);
    assert(!free_tile(3*12+4) && !free_tile(137) && free_tile(136));
    for (int n = 72; n; n--) {
        if (!hint(true)) {
            remix();
            assert(hint(true));
        }
        assert(selected != offset && free_tile(selected) && free_tile(offset));
        pick_tile(offset);
        assert(rack->remaining == (n-1)*2);
    }
    assert(pos.result);
    action(&ui, UNDO, NULL);
    assert(!pos.result && rack->remaining == 2 && hint(false));
}

static void cards(void)
{
    setup(KLONDIKE, 0);
    assert(t->stock == 24 && !ordered(6, 5));
    cards_t original = *t;
    for (int i = 0; i < 24; i++)
        draw_stock();
    assert(t->discarded == 24);
    draw_stock();
    assert(t->stock == 24 && !memcmp(original.deck, t->deck, 24));
    memset(t, 0, sizeof(*t));
    push(0, 3);
    push(0, 1);
    t->hidden[0] = 1;
    assert(!transfer(0, 1, 1));
    assert(transfer(0, 1, HOME_PILE) && !t->hidden[0]);
    push(1, 15);
    assert(transfer(HOME_PILE, 0, 1) && !t->foundation[0]);
    for (int i = 0; i < 3; i++) {
        setup(SPIDER, i);
        int repeats[53] = {0};
        for (int k = 0; k < 5; k++)
            draw_stock();
        assert(!t->stock && start_of(10) == 104);
        for (int j = 0; j < 104; j++)
            repeats[t->cards[j]]++;
        for (int j = 1; j <= (13<<i); j++)
            assert(repeats[j] == (8>>i));
    }
    memset(t, 0, sizeof(*t));
    for (int i = 13; i >= 1; i--)
        push(0, i);
    complete();
    assert(!t->count[0] && t->runs == 1);
    setup(FREECELL, 0);
    assert(start_of(8) == 52);
    memset(t, 0, sizeof(*t));
    push(0, 5);
    push(0, 17);
    push(1, 19);
    for (int i = 2; i < 8; i++)
        push(i, 20+i);
    for (int i = 0; i < 4; i++)
        push(CELL+i, 30+i);
    assert(!transfer(0, 0, 1));
    t->cells[1] = 0;
    assert(transfer(0, 0, 1) && t->count[1] == 3 && card_at(1, 2) == 17);
    action(&ui, UNDO, NULL);
    assert(t->count[0] == 2 && t->count[1] == 1);
}

static unsigned perft(const chess_t *p, int levels)
{
    if (!levels)
        return 1;
    unsigned total = 0;
    chess_t copy;
    for (int a = 0; a < 64; a++)
        if (p->square[a]*p->side > 0)
            for (int b = 0; b < 64; b++)
                if (move(p, a, b, QUEEN, &copy))
                    total += perft(&copy, levels-1);
    return total;
}

static void chess(void)
{
    setup(CHESS, 0);
    assert(perft(game, 4) == 197281);
    chess_t copy;
    game->square[61] = game->square[62] = 0;
    assert(move(game, 60, 62, QUEEN, &copy));
    assert(copy.square[61] == ROOK && !copy.square[63] && !(copy.rights&12));
    game->square[44] = -BISHOP;
    game->square[53] = 0;
    assert(!move(game, 60, 62, QUEEN, &copy));
    reset();
    game->square[28] = PAWN;
    game->square[27] = -PAWN;
    game->ep = 19;
    assert(move(game, 28, 19, QUEEN, &copy) && !copy.square[27] && copy.square[19] == PAWN);
    game->square[8] = PAWN;
    assert(move(game, 8, 1, KNIGHT, &copy) && copy.square[1] == KNIGHT);
    reset();
    const int mate[] = {53, 45, 12, 28, 54, 38, 3, 39};
    for (int i = 0; i < 8; i++)
        chess_click(BX+mate[i]%8*SIDE+1, BY+mate[i]/8*SIDE+1, false);
    assert(pos.moves == 4 && pos.result && game->check && !any_move());
}

int main(void)
{
    deal = 123456;
    mines();
    rooms_test();
    mahjong();
    cards();
    chess();
    puts("Minefield, eight Boxshift rooms, Mahjong, three card games and local chess: OK");
}
