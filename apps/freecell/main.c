#include "table.h"

const board_t board = {
    .name = "FreeCell", .kind = FREECELL,
    .tip = "Use the four cells. Right-click: send to foundation",
    .rules = {"Stack down in alternating colors. Park one card",
              "in each free cell. Empty columns and cells let",
              "you move longer runs. Build up by suit from Ace."},
    .init = cards_init, .draw = cards_draw, .click = cards_click
};
