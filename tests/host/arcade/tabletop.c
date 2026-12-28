#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "table.h"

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

static void setup(int kind, int variant)
{
    mode = kind;
    fixture.init = kind == MINES ? mines_init : kind == BOXES ? boxes_init : tiles_init;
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

int main(void)
{
    deal = 123456;
    mines();
    rooms_test();
    mahjong();
    puts("Board game rules: OK");
}
