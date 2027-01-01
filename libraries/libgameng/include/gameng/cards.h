#ifndef GAMENG_CARDS_H
#define GAMENG_CARDS_H

#include <gameng.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Card encoding: 0 = empty slot, < 0 = face-down back, 1..52 = suit*13 + rank. */
enum {
    GAMENG_CARD_W = 52,
    GAMENG_CARD_H = 72
};

static inline int gameng_card_rank(int card) { return (card - 1) % 13 + 1; }
static inline int gameng_card_suit(int card) { return (card - 1) / 13; }
static inline bool gameng_card_red(int card) { return (gameng_card_suit(card) & 1) != 0; }

void gameng_card_pip(gameng_gfx_t *g, int x, int y, int suit, int scale, uint32_t ink);
void gameng_card_draw(gameng_gfx_t *g, int x, int y, int card, bool active);

#ifdef __cplusplus
}
#endif

#endif
