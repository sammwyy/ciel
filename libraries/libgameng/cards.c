#include <gameng/cards.h>
#include "deck.h"

enum { CARD_INK = 0x181b27 };

void gameng_card_pip(gameng_gfx_t *g, int x, int y, int suit, int scale, uint32_t ink)
{
    static const uint16_t masks[4][11] = {
        {0x020,0x070,0x0f8,0x1fc,0x3fe,0x7ff,0x7ff,0x376,0x020,0x070,0x0f8},
        {0x000,0x18c,0x3de,0x7ff,0x7ff,0x3fe,0x1fc,0x0f8,0x070,0x020,0x000},
        {0x070,0x0f8,0x0f8,0x070,0x326,0x7ff,0x7ff,0x376,0x020,0x070,0x0f8},
        {0x020,0x070,0x070,0x0f8,0x1fc,0x3fe,0x1fc,0x0f8,0x070,0x070,0x020}
    };
    bool inverted = scale < 0;
    scale = gameng_abs(scale);
    for (int j = 0; j < 11; j++)
        for (int i = 0; i < 11; i++)
            if (masks[suit & 3][inverted ? 10 - j : j] & (1u << i))
                gameng_fill(g, x + i * scale, y + j * scale, scale, scale, ink);
}

static void card_spot(gameng_gfx_t *g, int x, int y, int suit, bool inverted, uint32_t ink)
{
    static const uint16_t masks[4][9] = {
        {0x010,0x038,0x07c,0x0fe,0x1ff,0x1ff,0x0d6,0x010,0x038},
        {0x000,0x0c6,0x1ef,0x1ff,0x1ff,0x0fe,0x07c,0x038,0x010},
        {0x038,0x07c,0x07c,0x038,0x1d7,0x1ff,0x0d6,0x010,0x038},
        {0x010,0x038,0x07c,0x07c,0x0fe,0x07c,0x07c,0x038,0x010}
    };
    for (int j = 0; j < 9; j++)
        for (int i = 0; i < 9; i++)
            if (masks[suit & 3][inverted ? 8 - j : j] & (1u << i))
                gameng_pixel(g, x + i, y + j, ink);
}

static void card_court(gameng_gfx_t *g, int x, int y, int rank, int suit)
{
    static const uint32_t dye[] = {
        ['K'] = 0x171729, ['W'] = 0xfffff6, ['Y'] = 0xffca27,
        ['R'] = 0xcc1527, ['B'] = 0x184093, ['G'] = 0x008450,
        ['F'] = 0xffdeb2, ['S'] = 0xe69767
    };
    gameng_frame(g, x + 7, y + 14, 38, 44, CARD_INK);
    for (int j = 0; j < 42; j++) {
        int py = y + 15 + j;
        if (py < g->canvas.ty || py >= g->canvas.ty + g->canvas.height)
            continue;
        const char *row = gameng_courts[rank - 11][j < 21 ? j : 41 - j];
        for (int i = 0; i < 36; i++) {
            int px = x + 8 + i;
            if (px < g->canvas.tx || px >= g->canvas.tx + g->canvas.width)
                continue;
            unsigned char index = (unsigned char)row[((j >= 21) ^ (suit >= 2)) ? 35 - i : i];
            if (index == '.')
                continue;
            if (!(suit & 1) && j >= 17 && j < 25 && (index == 'B' || index == 'R'))
                index = index == 'B' ? 'R' : 'B';
            g->canvas.tile[(py - g->canvas.ty) * g->canvas.width + (px - g->canvas.tx)] = dye[index];
        }
    }
}

static void card_indices(gameng_gfx_t *g, int x, int y, int rank, uint32_t ink)
{
    for (int j = 0; j < 10; j++)
        for (int i = 0; i < (rank == 10 ? 12 : 7); i++) {
            int glyph = rank == 10 && i >= 5 ? 0 : rank;
            int bit = glyph ? 6 - i : 11 - i;
            if (gameng_ranks[glyph][j] & (1u << bit)) {
                gameng_pixel(g, x + 4 + i, y + 3 + j, ink);
                gameng_pixel(g, x + GAMENG_CARD_W - 5 - i, y + GAMENG_CARD_H - 4 - j, ink);
            }
        }
}

void gameng_card_draw(gameng_gfx_t *g, int x, int y, int card, bool active)
{
    if (!gameng_visible(g, x, y, GAMENG_CARD_W, GAMENG_CARD_H))
        return;
    if (!card) {
        gameng_bevel(g, x, y, GAMENG_CARD_W, GAMENG_CARD_H, 0x01432e, 0x42936d);
        return;
    }
    uint32_t paper = active ? 0xffe28d : 0xfffdf5;
    gameng_fill(g, x + 1, y, GAMENG_CARD_W - 2, GAMENG_CARD_H, CARD_INK);
    gameng_fill(g, x, y + 1, GAMENG_CARD_W, GAMENG_CARD_H - 2, CARD_INK);
    gameng_fill(g, x + 1, y + 1, GAMENG_CARD_W - 2, GAMENG_CARD_H - 2, paper);
    if (card < 0) {
        gameng_fill(g, x + 4, y + 4, GAMENG_CARD_W - 8, GAMENG_CARD_H - 8, 0x16448b);
        for (int j = 6; j < GAMENG_CARD_H - 5; j += 3)
            for (int i = 6 + (j % 2) * 3; i < GAMENG_CARD_W - 5; i += 6)
                gameng_fill(g, x + i, y + j, 2, 2, 0x94caff);
        gameng_frame(g, x + 7, y + 7, GAMENG_CARD_W - 14, GAMENG_CARD_H - 14, 0xe2e7ff);
        return;
    }
    int s = gameng_card_suit(card), r = gameng_card_rank(card);
    uint32_t ink = (s & 1) ? 0xc61f2b : CARD_INK;
    card_indices(g, x, y, r, ink);
    gameng_card_pip(g, x + 18, y + 2, s, 1, ink);
    gameng_card_pip(g, x + 23, y + 59, s, -1, ink);
    if (r > 10) {
        card_court(g, x, y, r, s);
    } else if (r == 1) {
        gameng_card_pip(g, x + 15, y + 25, s, 2, ink);
    } else {
        if (r > 3) {
            int rows = r <= 5 ? 2 : r <= 8 ? 3 : 4;
            for (int i = 0; i < rows; i++) {
                int v = y + 15 + i * 33 / (rows - 1);
                card_spot(g, x + 8, v, s, v >= y + 36, ink);
                card_spot(g, x + 35, v, s, v >= y + 36, ink);
            }
        }
        if (r <= 3 || r == 8 || r == 10) {
            card_spot(g, x + 21, y + 18, s, false, ink);
            card_spot(g, x + 21, y + 45, s, true, ink);
        }
        if (r & 1)
            card_spot(g, x + 21, y + (r == 7 ? 23 : 31), s, false, ink);
    }
}
