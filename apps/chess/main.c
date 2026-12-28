#include "table.h"

enum { PAWN = 1, KNIGHT, BISHOP, ROOK, QUEEN, KING, SIDE = 44, BX = 54, BY = 16 };
static chess_t *const game = &pos.chess;
static const int promotions[] = {QUEEN, ROOK, BISHOP, KNIGHT};
static const char *piece_name[] = {"", "Pawn", "Knight", "Bishop", "Rook", "Queen", "King"};
static bool targets[64];

static void chess_init(void)
{
    static const int back[] = {ROOK, KNIGHT, BISHOP, QUEEN, KING, BISHOP, KNIGHT, ROOK};
    for (int i = 0; i < 8; i++) {
        game->square[i] = -back[i];
        game->square[8+i] = -PAWN;
        game->square[48+i] = PAWN;
        game->square[56+i] = back[i];
    }
    game->side = 1;
    game->rights = 15;
    game->ep = game->from = game->to = -1;
}

static bool attacks(const chess_t *p, int from, int to)
{
    int piece = p->square[from];
    int dx = to%8-from%8, dy = to/8-from/8;
    int w = magnitude(dx), h = magnitude(dy);
    if (!piece || from == to)
        return false;
    switch (magnitude(piece)) {
    case KING: return w <= 1 && h <= 1;
    case PAWN: return w == 1 && dy == (piece > 0 ? -1 : 1);
    case KNIGHT: return w*h == 2;
    case ROOK: if (w && h) return false; break;
    case BISHOP: if (w != h) return false; break;
    case QUEEN: if (w && h && w != h) return false; break;
    }
    int step = (dx > 0)-(dx < 0)+8*((dy > 0)-(dy < 0));
    for (int i = from+step; i != to; i += step)
        if (p->square[i])
            return false;
    return true;
}

static bool threatened(const chess_t *p, int cell, int side)
{
    for (int i = 0; i < 64; i++)
        if (p->square[i]*side < 0 && attacks(p, i, cell))
            return true;
    return false;
}

static bool check(const chess_t *p, int side)
{
    for (int i = 0; i < 64; i++)
        if (p->square[i] == side*KING)
            return threatened(p, i, side);
    return true;
}

static int rights(int square)
{
    switch (square) {
    case 0: return 1;
    case 7: return 2;
    case 56: return 4;
    case 63: return 8;
    default: return 0;
    }
}

/* Validate on a copy, including the discovered attack after en passant. */
static bool move(const chess_t *p, int from, int to, int promotion, chess_t *out)
{
    int side = p->side, kind = p->square[from]*side, victim = p->square[to]*side;
    if (kind <= 0 || victim > 0 || victim == -KING)
        return false;
    *out = *p;
    out->ep = -1;
    int delta = to-from;
    if (kind == PAWN) {
        int step = -8*side;
        if (delta == step && !victim) {
            /* Ordinary advance. */
        } else if (delta == step*2 && from/8 == (side > 0 ? 6 : 1) &&
                   !victim && !p->square[from+step])
            out->ep = from+step;
        else if (!attacks(p, from, to) || (!victim && to != p->ep))
            return false;
        else if (!victim)
            out->square[to-step] = 0;
        if (to/8 == 0 || to/8 == 7)
            kind = promotion;
    } else if (kind == KING && magnitude(delta) == 2) {
        int dir = delta/2, rook = from+(dir == 1 ? 3 : -4);
        if (from != (side > 0 ? 60 : 4) || !(p->rights&rights(rook)) ||
            p->square[rook] != side*ROOK || threatened(p, from, side) ||
            threatened(p, from+dir, side))
            return false;
        for (int i = from+dir; i != rook; i += dir)
            if (p->square[i])
                return false;
        out->square[rook] = 0;
        out->square[from+dir] = side*ROOK;
    } else if (!attacks(p, from, to))
        return false;
    if (kind == KING)
        out->rights &= side > 0 ? ~12 : ~3;
    out->rights &= ~(rights(from)|rights(to));
    out->square[to] = side*kind;
    out->square[from] = 0;
    out->quiet = victim || magnitude(p->square[from]) == PAWN ? 0 : p->quiet+1;
    out->side = -side;
    out->from = from;
    out->to = to;
    return !check(out, side);
}

static bool any_move(void)
{
    chess_t copy;
    for (int i = 0; i < 64; i++)
        if (game->square[i]*game->side > 0)
            for (int j = 0; j < 64; j++)
                if (move(game, i, j, QUEEN, &copy))
                    return true;
    return false;
}

static bool insufficient(void)
{
    int knights = 0, bishops = 0;
    for (int i = 0; i < 64; i++) {
        switch (magnitude(game->square[i])) {
        case PAWN: case ROOK: case QUEEN: return false;
        case KNIGHT: knights++; break;
        case BISHOP: bishops |= 1<<((i+i/8)&1); break;
        }
    }
    return knights ? knights == 1 && !bishops : bishops != 3;
}

static void play(int to, int promotion)
{
    chess_t copy;
    if (!move(game, selected, to, promotion, &copy))
        return;
    bool capture = game->square[to] || (to == game->ep && magnitude(game->square[selected]) == PAWN);
    remember();
    *game = copy;
    offset = 0;
    game->check = check(game, game->side);
    if (!any_move())
        pos.result = !game->check ? "Stalemate - draw" :
                     game->side > 0 ? "Checkmate - Black wins" : "Checkmate - White wins";
    else if (insufficient())
        pos.result = "Draw - insufficient material";
    else if (game->quiet >= 100)
        pos.result = "Draw - fifty moves";
    feedback(pos.result ? WIN : game->check ? CHECK : capture ? CAPTURE : CHESS_MOVE, 6);
}

static void chess_click(int x, int y, bool right)
{
    (void)right;
    if (offset) {
        for (int i = 0; i < 4; i++)
            if (inside(x, y, 439, 150+46*i, 143, 44)) {
                play(offset-1, promotions[i]);
                return;
            }
        offset = 0;
        selected = -1;
        return;
    }
    if (!inside(x, y, BX, BY, SIDE*8, SIDE*8)) {
        selected = -1;
        return;
    }
    int cell = (y-BY)/SIDE*8+(x-BX)/SIDE;
    if (selected == cell)
        selected = -1;
    else if (game->square[cell]*game->side > 0) {
        selected = cell;
        feedback(PICK_UP, 0);
        chess_t copy;
        for (int i = 0; i < 64; i++)
            targets[i] = move(game, selected, i, QUEEN, &copy);
    } else if (selected >= 0 && targets[cell]) {
        if (magnitude(game->square[selected]) == PAWN && (cell/8 == 0 || cell/8 == 7))
            offset = cell+1;
        else
            play(cell, QUEEN);
    }
}

/* Two-tone 16x16 silhouettes. An outline keeps either army legible on
 * both woods without an external font or a sprite sheet. */
static void piece(canvas_t *c, int x, int y, int value)
{
    static const uint16_t art[6][16] = {
        {0,0,0,0x0180,0x03c0,0x07e0,0x07e0,0x03c0,0x07e0,0x0180,0x03c0,0x07e0,0x0ff0,0x1ff8,0,0},
        {0x0240,0x07c0,0x0fe0,0x1df0,0x3ff8,0x7ff8,0x73f8,0x61f8,0x03f8,0x07f8,0x0ff8,0x1ff8,0x0ff0,0x1ff8,0x3ffc,0},
        {0x0180,0x03c0,0x0180,0x03c0,0x0760,0x0ef0,0x1df8,0x1ff8,0x0ff0,0x03c0,0x0ff0,0x03c0,0x07e0,0x1ff8,0x3ffc,0},
        {0,0x399c,0x399c,0x3ffc,0x3ffc,0x1ff8,0x0ff0,0x07e0,0x07e0,0x07e0,0x07e0,0x0ff0,0x1ff8,0x0ff0,0x3ffc,0},
        {0x0180,0x1188,0x4992,0x6db6,0x6db6,0x3ffc,0x3ffc,0x1ff8,0x0ff0,0x1ff8,0x07e0,0x07e0,0x0ff0,0x1ff8,0x3ffc,0},
        {0x0180,0x07e0,0x0180,0x0180,0x1db8,0x3ffc,0x3ffc,0x3ffc,0x1ff8,0x0ff0,0x1ff8,0x07e0,0x0ff0,0x1ff8,0x3ffc,0}
    };
    const uint16_t *rows = art[magnitude(value)-1];
    unsigned edge = value > 0 ? 0x432817 : 0x140f0c;
    unsigned body = value > 0 ? 0xfff4d4 : 0x29293a;
    for (int j = 0; j < 16; j++) {
        for (int i = 0; i < 16; i++)
            if (rows[j]&(0x8000>>i))
                ciel_canvas_fill(c, x+2*i-1, y+2*j-1, 4, 4, edge);
    }
    for (int j = 0; j < 16; j++)
        for (int i = 0; i < 16; i++)
            if (rows[j]&(0x8000>>i)) {
                bool rim = !j || !(rows[j-1]&(0x8000>>i));
                ciel_canvas_fill(c, x+2*i, y+2*j, 2, 2, body);
                if (rim)
                    ciel_canvas_fill(c, x+2*i, y+2*j, 2, 1, value > 0 ? 0xffffff : 0x787b90);
            }
}

static void chess_draw(canvas_t *c)
{
    ciel_canvas_fill(c, BX-5, BY-5, 362, 362, 0x53361e);
    relief(c, BX-5, BY-5, 362, 362, 0xffcd94, INK);
    for (int i = 0; i < 8; i++) {
        char file[] = {'a'+i, 0};
        number(c, BX-20, BY+14+i*SIDE, 8-i, LINEN);
        label(c, BX+18+i*SIDE, 368, file, LINEN);
    }
    for (int i = 0; i < 64; i++) {
        int x = BX+i%8*SIDE, y = BY+i/8*SIDE;
        if (!visible(c, x, y, SIDE, SIDE))
            continue;
        unsigned wood = (i+i/8)&1 ? 0xb4764c : 0xffdaa2;
        if (i == game->from || i == game->to)
            wood = 0xe7c361;
        if (selected == i)
            wood = 0xffed5c;
        if (game->check && game->square[i] == game->side*KING)
            wood = 0xf27260;
        ciel_canvas_fill(c, x, y, SIDE, SIDE, wood);
        if (game->square[i] && !(frames_left && i == game->to))
            piece(c, x+6, y+6, game->square[i]);
        if (selected >= 0 && targets[i]) {
            if (game->square[i]) {
                ciel_canvas_frame(c, x+1, y+1, 42, 42, 0xba1f22);
                ciel_canvas_frame(c, x+2, y+2, 40, 40, 0xba1f22);
            } else
                dot(c, x+22, y+22, 5, 0x177450);
        }
    }
    if (frames_left && game->to >= 0) {
        int x = BX+6+slide(game->from%8*SIDE, game->to%8*SIDE);
        int y = BY+6+slide(game->from/8*SIDE, game->to/8*SIDE);
        if (visible(c, x, y, 32, 32))
            piece(c, x, y, game->square[game->to]);
    }
    label(c, 440, 30, "Local match", LINEN);
    label(c, 440, 58, "Move", LINEN);
    number(c, 490, 58, 1+pos.moves/2, LINEN);
    label(c, 440, 88, pos.result ? "Game over" : game->side > 0 ? "White to move" : "Black to move", LINEN);
    if (game->check)
        label(c, 440, 110, "Check", 0xffcb57);
    if (offset) {
        label(c, 440, 132, "Promote to:", LINEN);
        for (int i = 0; i < 4; i++) {
            int y = 150+46*i;
            ciel_canvas_fill(c, 439, y, 143, 44, 0xf5ce96);
            relief(c, 439, y, 143, 44, LINEN, INK);
            piece(c, 444, y+6, game->side*promotions[i]);
            label(c, 492, y+14, piece_name[promotions[i]], INK);
        }
    } else if (game->from >= 0) {
        char last[] = {'a'+game->from%8, '8'-game->from/8, '-',
                       'a'+game->to%8, '8'-game->to/8, 0};
        label(c, 440, 167, "Last move", LINEN);
        label(c, 440, 189, last, LINEN);
    }
}

const board_t board = {
    .name = "Chess", .kind = CHESS,
    .tip = "Two players. Click a piece, then a marked square",
    .rules = {"White moves first. Select a piece to see moves.",
              "Move the king two squares to castle. Select a",
              "promotion piece on the right. U takes back a ply."},
    .init = chess_init, .draw = chess_draw, .click = chess_click
};
