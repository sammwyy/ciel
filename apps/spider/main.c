#include "table.h"

const board_t board = {
    .name = "Spider", .kind = SPIDER,
    .tip = "Build ordered runs of one suit. Click stock to deal a row",
    .rules = {"Stack down by rank. Move runs of the same suit.",
              "King-to-Ace runs leave the table automatically.",
              "Fill empty columns before dealing another row."},
    .options = {"One suit", "Two suits", "Four suits"},
    .init = cards_init, .draw = cards_draw, .click = cards_click
};
