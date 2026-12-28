#include "table.h"

const board_t board = {
    .name = "Klondike", .kind = KLONDIKE,
    .tip = "Click or drag cards. Right-click: send to foundation",
    .rules = {"Stack downward, alternating red and black.",
              "Kings start columns. Build up by suit from Ace.",
              "Click the stock to draw one or recycle the waste."},
    .init = cards_init, .draw = cards_draw, .click = cards_click
};
