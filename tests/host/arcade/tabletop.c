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
#define board boxshift
#include "../boxshift/main.c"
#undef board

static void setup(int kind, int variant)
{
    mode = kind;
    fixture.init = boxes_init;
    start(variant);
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

int main(void)
{
    deal = 123456;
    rooms_test();
    puts("Board game rules: OK");
}
