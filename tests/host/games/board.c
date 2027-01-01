#include <assert.h>
#include <stdio.h>
#include <string.h>

#if defined(TEST_minefield)
#include "minefield/main.c"
static void run_test(void)
{
    gameng_t eng;
    mines_game_t m;
    gameng_headless_init(&eng, &mines_config, &m, 123456u);
    for (int size = 0; size < 3; size++) {
        gameng_start(&eng, size);
        int n = m.w * m.h;
        mines_dig(&eng, &m, 0, true);
        mines_dig(&eng, &m, 0, false);
        assert(!m.opened);
        mines_dig(&eng, &m, 0, true);
        mines_dig(&eng, &m, 0, false);
        assert(m.grid[0] == OPEN && m.opened >= 4);
        int count = 0;
        for (int i = 0; i < n; i++) {
            if (m.grid[i] & MINE)
                count++;
            else if (!(m.grid[i] & OPEN))
                mines_dig(&eng, &m, i, false);
        }
        assert(count == m.count && m.opened == n - count && eng.result && m.hit < 0);
        gameng_reset(&eng);
        mines_dig(&eng, &m, 0, false);
        int k = 0;
        while (!(m.grid[k] & MINE))
            k++;
        mines_dig(&eng, &m, k, false);
        assert(m.hit == k && eng.result);
    }
    puts("Minefield rules: OK");
}

#elif defined(TEST_boxshift)
#include "boxshift/main.c"
static void run_test(void)
{
    static const char *const paths[BOXES_ROOMS] = {
        "rrrllddrr", "rruurulllrdddlllluurrrurrddlulur", "dulll",
        "udluldrrrrurd", "rudlurdrurduuullldurrddldllurrrdru",
        "ullullddruurdrrrurrddluuldllddrrluurrddlldll",
        "drruuulllldlurrrrrdddllulluldrrrrrurd",
        "ullrrrrdrddlllluuruldddrruulurdddluuuululldduurrddlruullldddrrurddrdllruuuurrurrdduullddrluurrrdddllulddldrr"
    };
    gameng_t eng;
    boxes_game_t b;
    gameng_headless_init(&eng, &boxes_config, &b, 123456u);
    for (int i = 0; i < BOXES_ROOMS; i++) {
        gameng_start(&eng, i);
        for (const char *p = paths[i]; *p; p++)
            boxes_walk(&eng, &b, *p == 'l' ? -1 : *p == 'r' ? 1 : *p == 'u' ? -12 : 12);
        assert(eng.result && b.state.pushes);
        assert(gameng_undo_pop(&eng));
        assert(!eng.result);
    }
    puts("Boxshift rules (8 rooms): OK");
}

#elif defined(TEST_mahjong)
#include "mahjong/main.c"
static void run_test(void)
{
    gameng_t eng;
    mahjong_game_t m;
    gameng_headless_init(&eng, &mahjong_config, &m, 123456u);
    gameng_start(&eng, 0);
    assert(!mahjong_free_tile(&m, 3 * 12 + 4) && !mahjong_free_tile(&m, 137) &&
           mahjong_free_tile(&m, 136));
    for (int n = 72; n; n--) {
        if (!mahjong_hint(&m, true)) {
            mahjong_remix(&eng, &m);
            assert(mahjong_hint(&m, true));
        }
        assert(m.selected != m.hint_mate && mahjong_free_tile(&m, m.selected) &&
               mahjong_free_tile(&m, m.hint_mate));
        mahjong_pick(&eng, &m, m.hint_mate);
        assert(m.state.remaining == (n - 1) * 2);
    }
    assert(eng.result);
    assert(gameng_undo_pop(&eng));
    assert(!eng.result && m.state.remaining == 2 && mahjong_hint(&m, false));
    puts("Mahjong rules: OK");
}

#elif defined(TEST_chess)
#include "chess/main.c"
static unsigned perft(const chess_state_t *p, int levels)
{
    if (!levels)
        return 1;
    unsigned total = 0;
    chess_state_t copy;
    for (int a = 0; a < 64; a++)
        if (p->square[a] * p->side > 0)
            for (int b = 0; b < 64; b++)
                if (chess_move(p, a, b, QUEEN, &copy))
                    total += perft(&copy, levels - 1);
    return total;
}

static void run_test(void)
{
    gameng_t eng;
    chess_game_t c;
    gameng_headless_init(&eng, &chess_config, &c, 123456u);
    gameng_start(&eng, 0);
    assert(perft(&c.state, 4) == 197281);

    chess_state_t copy;
    c.state.square[61] = c.state.square[62] = 0;
    assert(chess_move(&c.state, 60, 62, QUEEN, &copy));
    assert(copy.square[61] == ROOK && !copy.square[63] && !(copy.rights & 12));
    c.state.square[44] = -BISHOP;
    c.state.square[53] = 0;
    assert(!chess_move(&c.state, 60, 62, QUEEN, &copy));

    gameng_reset(&eng);
    c.state.square[28] = PAWN;
    c.state.square[27] = -PAWN;
    c.state.ep = 19;
    assert(chess_move(&c.state, 28, 19, QUEEN, &copy) && !copy.square[27] && copy.square[19] == PAWN);
    c.state.square[8] = PAWN;
    assert(chess_move(&c.state, 8, 1, KNIGHT, &copy) && copy.square[1] == KNIGHT);

    gameng_reset(&eng);
    const int mate[] = {53, 45, 12, 28, 54, 38, 3, 39};
    for (int i = 0; i < 8; i++)
        chess_click(&eng, &c, BX + (mate[i] % 8) * SIDE + 1, BY + (mate[i] / 8) * SIDE + 1, GAMENG_MOUSE_LEFT);
    assert(eng.moves == 4 && eng.result && c.state.check && !chess_any_move(&c.state));
    assert(gameng_undo_pop(&eng) && !eng.result && eng.moves == 3);
    puts("Chess rules (perft 4, castling, en passant, promotion, mate): OK");
}

#elif defined(TEST_klondike)
#include "klondike/main.c"
static void run_test(void)
{
    gameng_t eng;
    klondike_game_t k;
    gameng_headless_init(&eng, &klondike_config, &k, 123456u);
    gameng_start(&eng, 0);
    assert(k.state.stock == 24 && !klondike_ordered(&k.state, 6, 5));
    klondike_state_t original = k.state;
    for (int i = 0; i < 24; i++)
        klondike_draw_stock(&eng, &k);
    assert(k.state.discarded == 24);
    klondike_draw_stock(&eng, &k);
    assert(k.state.stock == 24 && !memcmp(original.deck, k.state.deck, 24));

    memset(&k.state, 0, sizeof(k.state));
    push_card(&k.state, 0, 3);
    push_card(&k.state, 0, 1);
    k.state.hidden[0] = 1;
    assert(!klondike_transfer(&eng, &k, 0, 1, 1));
    assert(klondike_transfer(&eng, &k, 0, 1, HOME) && !k.state.hidden[0]);
    push_card(&k.state, 1, 15);
    assert(klondike_transfer(&eng, &k, HOME, 0, 1) && !k.state.foundation[0]);
    assert(gameng_undo_pop(&eng) && k.state.foundation[0] == 1);
    puts("Klondike rules: OK");
}

#elif defined(TEST_spider)
#include "spider/main.c"
static void run_test(void)
{
    gameng_t eng;
    spider_game_t g;
    gameng_headless_init(&eng, &spider_config, &g, 123456u);
    for (int i = 0; i < 3; i++) {
        gameng_start(&eng, i);
        int repeats[53] = {0};
        for (int k = 0; k < 5; k++)
            spider_deal(&eng, &g);
        assert(!g.state.stock && start_of(&g.state, COLS) == 104);
        for (int j = 0; j < 104; j++)
            repeats[g.state.cards[j]]++;
        for (int j = 1; j <= (13 << i); j++)
            assert(repeats[j] == (8 >> i));
    }
    memset(&g.state, 0, sizeof(g.state));
    for (int i = 13; i >= 1; i--)
        push_card(&g.state, 0, (uint8_t)i);
    spider_complete(&eng, &g.state);
    assert(!g.state.count[0] && g.state.runs == 1);
    puts("Spider rules: OK");
}

#elif defined(TEST_freecell)
#include "freecell/main.c"
static void run_test(void)
{
    gameng_t eng;
    freecell_game_t f;
    gameng_headless_init(&eng, &freecell_config, &f, 123456u);
    gameng_start(&eng, 0);
    assert(start_of(&f.state, COLS) == 52);

    memset(&f.state, 0, sizeof(f.state));
    push_card(&f.state, 0, 5);
    push_card(&f.state, 0, 17);
    push_card(&f.state, 1, 19);
    for (int i = 2; i < COLS; i++)
        push_card(&f.state, i, (uint8_t)(20 + i));
    for (int i = 0; i < 4; i++)
        push_card(&f.state, CELL + i, (uint8_t)(30 + i));
    assert(!freecell_transfer(&eng, &f, 0, 0, 1));
    f.state.cells[1] = 0;
    assert(freecell_transfer(&eng, &f, 0, 0, 1) && f.state.count[1] == 3 &&
           card_at(&f.state, 1, 2) == 17);
    assert(gameng_undo_pop(&eng));
    assert(f.state.count[0] == 2 && f.state.count[1] == 1);
    puts("FreeCell rules: OK");
}

#else
#error "Define TEST_<board_game>"
#endif

int main(void)
{
    run_test();
    return 0;
}
