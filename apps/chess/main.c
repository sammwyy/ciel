#include <gameng.h>
#include <string.h>

enum {
    TW = 608, TH = 384, FELT = 0x086845, LINEN = 0xfff8da, INK = 0x181b27,
    PAWN = 1, KNIGHT, BISHOP, ROOK, QUEEN, KING,
    SIDE = 44, BX = 54, BY = 16, HISTORY = 32
};

typedef struct {
    int8_t square[64];
    int side, rights, ep, quiet, from, to;
    bool check;
} chess_state_t;

typedef struct {
    chess_state_t state;
    chess_state_t history[HISTORY];
    int selected;
    int promo_target;
    bool targets[64];
} chess_game_t;

static const int promotions[] = {QUEEN, ROOK, BISHOP, KNIGHT};
static const char *const piece_name[] = {"", "Pawn", "Knight", "Bishop", "Rook", "Queen", "King"};

static const gameng_phrase_t sfx_pick    = { 45,  67,  28, 0, 0, {74} };
static const gameng_phrase_t sfx_move    = { 12, 100,  32, 0, 0, {50} };
static const gameng_phrase_t sfx_capture = { 12, 115,  49, 4, 0, {58, 42} };
static const gameng_phrase_t sfx_check   = {  4, 114, 110, 8, 0, {64, 70} };
static const gameng_phrase_t sfx_back    = { 45,  73,  36, 4, 0, {67, 60} };
static const gameng_phrase_t sfx_win     = {  8, 112, 160, 8, 0, {67, 72, 76, 79, 84} };

static void chess_init(gameng_t *eng, void *user, int option)
{
    (void)option;
    chess_game_t *c = (chess_game_t *)user;
    memset(&c->state, 0, sizeof(c->state));
    memset(c->targets, 0, sizeof(c->targets));
    c->selected = -1;
    c->promo_target = 0;

    static const int8_t back[] = {ROOK, KNIGHT, BISHOP, QUEEN, KING, BISHOP, KNIGHT, ROOK};
    for (int i = 0; i < 8; i++) {
        c->state.square[i] = (int8_t)-back[i];
        c->state.square[8 + i] = -PAWN;
        c->state.square[48 + i] = PAWN;
        c->state.square[56 + i] = back[i];
    }
    c->state.side = 1;
    c->state.rights = 15;
    c->state.ep = c->state.from = c->state.to = -1;
    gameng_undo_attach(eng, &c->state, sizeof(c->state), c->history, HISTORY);
}

static bool chess_attacks(const chess_state_t *p, int from, int to)
{
    int piece = p->square[from];
    int dx = to % 8 - from % 8, dy = to / 8 - from / 8;
    int w = gameng_abs(dx), h = gameng_abs(dy);
    if (!piece || from == to)
        return false;
    switch (gameng_abs(piece)) {
    case KING: return w <= 1 && h <= 1;
    case PAWN: return w == 1 && dy == (piece > 0 ? -1 : 1);
    case KNIGHT: return w * h == 2;
    case ROOK: if (w && h) return false; break;
    case BISHOP: if (w != h) return false; break;
    case QUEEN: if (w && h && w != h) return false; break;
    }
    int step = (dx > 0) - (dx < 0) + 8 * ((dy > 0) - (dy < 0));
    for (int i = from + step; i != to; i += step)
        if (p->square[i])
            return false;
    return true;
}

static bool chess_threatened(const chess_state_t *p, int cell, int side)
{
    for (int i = 0; i < 64; i++)
        if (p->square[i] * side < 0 && chess_attacks(p, i, cell))
            return true;
    return false;
}

static bool chess_in_check(const chess_state_t *p, int side)
{
    for (int i = 0; i < 64; i++)
        if (p->square[i] == side * KING)
            return chess_threatened(p, i, side);
    return true;
}

static int castle_rights(int square)
{
    switch (square) {
    case 0: return 1;
    case 7: return 2;
    case 56: return 4;
    case 63: return 8;
    default: return 0;
    }
}

static bool chess_move(const chess_state_t *p, int from, int to, int promotion, chess_state_t *out)
{
    int side = p->side, kind = p->square[from] * side, victim = p->square[to] * side;
    if (kind <= 0 || victim > 0 || victim == -KING)
        return false;
    *out = *p;
    out->ep = -1;
    int delta = to - from;
    if (kind == PAWN) {
        int step = -8 * side;
        if (delta == step && !victim) {
            /* Ordinary advance. */
        } else if (delta == step * 2 && from / 8 == (side > 0 ? 6 : 1) &&
                   !victim && !p->square[from + step]) {
            out->ep = from + step;
        } else if (!chess_attacks(p, from, to) || (!victim && to != p->ep)) {
            return false;
        } else if (!victim) {
            out->square[to - step] = 0;
        }
        if (to / 8 == 0 || to / 8 == 7)
            kind = promotion;
    } else if (kind == KING && gameng_abs(delta) == 2) {
        int dir = delta / 2, rook = from + (dir == 1 ? 3 : -4);
        if (from != (side > 0 ? 60 : 4) || !(p->rights & castle_rights(rook)) ||
            p->square[rook] != side * ROOK || chess_threatened(p, from, side) ||
            chess_threatened(p, from + dir, side))
            return false;
        for (int i = from + dir; i != rook; i += dir)
            if (p->square[i])
                return false;
        out->square[rook] = 0;
        out->square[from + dir] = (int8_t)(side * ROOK);
    } else if (!chess_attacks(p, from, to)) {
        return false;
    }
    if (kind == KING)
        out->rights &= side > 0 ? ~12 : ~3;
    out->rights &= ~(castle_rights(from) | castle_rights(to));
    out->square[to] = (int8_t)(side * kind);
    out->square[from] = 0;
    out->quiet = victim || gameng_abs(p->square[from]) == PAWN ? 0 : p->quiet + 1;
    out->side = -side;
    out->from = from;
    out->to = to;
    return !chess_in_check(out, side);
}

static bool chess_any_move(const chess_state_t *p)
{
    chess_state_t copy;
    for (int i = 0; i < 64; i++)
        if (p->square[i] * p->side > 0)
            for (int j = 0; j < 64; j++)
                if (chess_move(p, i, j, QUEEN, &copy))
                    return true;
    return false;
}

static bool chess_insufficient(const chess_state_t *p)
{
    int knights = 0, bishops = 0;
    for (int i = 0; i < 64; i++) {
        switch (gameng_abs(p->square[i])) {
        case PAWN: case ROOK: case QUEEN: return false;
        case KNIGHT: knights++; break;
        case BISHOP: bishops |= 1 << ((i + i / 8) & 1); break;
        }
    }
    return knights ? knights == 1 && !bishops : bishops != 3;
}

static void chess_play(gameng_t *eng, chess_game_t *c, int to, int promotion)
{
    chess_state_t copy;
    if (!chess_move(&c->state, c->selected, to, promotion, &copy))
        return;
    bool capture = c->state.square[to] ||
                   (to == c->state.ep && gameng_abs(c->state.square[c->selected]) == PAWN);
    gameng_undo_push(eng);
    c->state = copy;
    c->selected = -1;
    c->promo_target = 0;
    c->state.check = chess_in_check(&c->state, c->state.side);
    if (!chess_any_move(&c->state))
        gameng_set_result(eng, !c->state.check ? "Stalemate - draw"
                               : c->state.side > 0 ? "Checkmate - Black wins"
                                                   : "Checkmate - White wins");
    else if (chess_insufficient(&c->state))
        gameng_set_result(eng, "Draw - insufficient material");
    else if (c->state.quiet >= 100)
        gameng_set_result(eng, "Draw - fifty moves");
    gameng_sfx_phrase(eng, eng->result ? &sfx_win : c->state.check ? &sfx_check
                           : capture ? &sfx_capture : &sfx_move);
    gameng_animate(eng, 6);
}

static void chess_click(gameng_t *eng, void *user, int x, int y, unsigned buttons)
{
    (void)buttons;
    chess_game_t *c = (chess_game_t *)user;
    if (c->promo_target) {
        for (int i = 0; i < 4; i++)
            if (gameng_inside(x, y, 439, 150 + 46 * i, 143, 44)) {
                chess_play(eng, c, c->promo_target - 1, promotions[i]);
                return;
            }
        c->promo_target = 0;
        c->selected = -1;
        return;
    }
    if (!gameng_inside(x, y, BX, BY, SIDE * 8, SIDE * 8)) {
        c->selected = -1;
        return;
    }
    int cell = (y - BY) / SIDE * 8 + (x - BX) / SIDE;
    if (c->selected == cell) {
        c->selected = -1;
    } else if (c->state.square[cell] * c->state.side > 0) {
        c->selected = cell;
        gameng_sfx_phrase(eng, &sfx_pick);
        chess_state_t copy;
        for (int i = 0; i < 64; i++)
            c->targets[i] = chess_move(&c->state, c->selected, i, QUEEN, &copy);
    } else if (c->selected >= 0 && c->targets[cell]) {
        if (gameng_abs(c->state.square[c->selected]) == PAWN && (cell / 8 == 0 || cell / 8 == 7))
            c->promo_target = cell + 1;
        else
            chess_play(eng, c, cell, QUEEN);
    }
}

static void chess_key(gameng_t *eng, void *user, unsigned k, unsigned mods)
{
    (void)eng; (void)mods;
    chess_game_t *c = (chess_game_t *)user;
    if (k == CIEL_KEY_ESCAPE) {
        c->selected = -1;
        c->promo_target = 0;
    }
}

static void chess_undo(gameng_t *eng, void *user)
{
    chess_game_t *c = (chess_game_t *)user;
    c->selected = -1;
    c->promo_target = 0;
    gameng_sfx_phrase(eng, &sfx_back);
}

static void draw_piece(gameng_gfx_t *g, int x, int y, int value)
{
    static const uint16_t art[6][16] = {
        {0,0,0,0x0180,0x03c0,0x07e0,0x07e0,0x03c0,0x07e0,0x0180,0x03c0,0x07e0,0x0ff0,0x1ff8,0,0},
        {0x0240,0x07c0,0x0fe0,0x1df0,0x3ff8,0x7ff8,0x73f8,0x61f8,0x03f8,0x07f8,0x0ff8,0x1ff8,0x0ff0,0x1ff8,0x3ffc,0},
        {0x0180,0x03c0,0x0180,0x03c0,0x0760,0x0ef0,0x1df8,0x1ff8,0x0ff0,0x03c0,0x0ff0,0x03c0,0x07e0,0x1ff8,0x3ffc,0},
        {0,0x399c,0x399c,0x3ffc,0x3ffc,0x1ff8,0x0ff0,0x07e0,0x07e0,0x07e0,0x07e0,0x0ff0,0x1ff8,0x0ff0,0x3ffc,0},
        {0x0180,0x1188,0x4992,0x6db6,0x6db6,0x3ffc,0x3ffc,0x1ff8,0x0ff0,0x1ff8,0x07e0,0x07e0,0x0ff0,0x1ff8,0x3ffc,0},
        {0x0180,0x07e0,0x0180,0x0180,0x1db8,0x3ffc,0x3ffc,0x3ffc,0x1ff8,0x0ff0,0x1ff8,0x07e0,0x0ff0,0x1ff8,0x3ffc,0}
    };
    const uint16_t *rows = art[gameng_abs(value) - 1];
    uint32_t edge = value > 0 ? 0x432817 : 0x140f0c;
    uint32_t body = value > 0 ? 0xfff4d4 : 0x29293a;
    for (int j = 0; j < 16; j++)
        for (int i = 0; i < 16; i++)
            if (rows[j] & (0x8000u >> i))
                gameng_fill(g, x + 2 * i - 1, y + 2 * j - 1, 4, 4, edge);
    for (int j = 0; j < 16; j++)
        for (int i = 0; i < 16; i++)
            if (rows[j] & (0x8000u >> i)) {
                bool rim = !j || !(rows[j - 1] & (0x8000u >> i));
                gameng_fill(g, x + 2 * i, y + 2 * j, 2, 2, body);
                if (rim)
                    gameng_fill(g, x + 2 * i, y + 2 * j, 2, 1, value > 0 ? 0xffffff : 0x787b90);
            }
}

static void chess_draw(gameng_t *eng, gameng_gfx_t *g, void *user)
{
    chess_game_t *c = (chess_game_t *)user;
    gameng_fill(g, BX - 5, BY - 5, 362, 362, 0x53361e);
    gameng_bevel(g, BX - 5, BY - 5, 362, 362, 0xffcd94, INK);
    for (int i = 0; i < 8; i++) {
        char file[2] = {(char)('a' + i), 0};
        gameng_number(g, BX - 20, BY + 14 + i * SIDE, 8 - i, LINEN);
        gameng_text(g, BX + 18 + i * SIDE, 368, file, LINEN);
    }
    int anim = gameng_anim_frames(eng);
    for (int i = 0; i < 64; i++) {
        int x = BX + (i % 8) * SIDE, y = BY + (i / 8) * SIDE;
        if (!gameng_visible(g, x, y, SIDE, SIDE))
            continue;
        uint32_t wood = ((i + i / 8) & 1) ? 0xb4764c : 0xffdaa2;
        if (i == c->state.from || i == c->state.to)
            wood = 0xe7c361;
        if (c->selected == i)
            wood = 0xffed5c;
        if (c->state.check && c->state.square[i] == c->state.side * KING)
            wood = 0xf27260;
        gameng_fill(g, x, y, SIDE, SIDE, wood);
        if (c->state.square[i] && !(anim && i == c->state.to))
            draw_piece(g, x + 6, y + 6, c->state.square[i]);
        if (c->selected >= 0 && c->targets[i]) {
            if (c->state.square[i]) {
                gameng_frame(g, x + 1, y + 1, 42, 42, 0xba1f22);
                gameng_frame(g, x + 2, y + 2, 40, 40, 0xba1f22);
            } else {
                gameng_disc(g, x + 22, y + 22, 5, 0x177450);
            }
        }
    }
    if (anim && c->state.to >= 0) {
        int x = BX + 6 + gameng_anim_slide(eng, (c->state.from % 8) * SIDE, (c->state.to % 8) * SIDE);
        int y = BY + 6 + gameng_anim_slide(eng, (c->state.from / 8) * SIDE, (c->state.to / 8) * SIDE);
        if (gameng_visible(g, x, y, 32, 32))
            draw_piece(g, x, y, c->state.square[c->state.to]);
    }
    gameng_text_bold(g, 440, 30, "Local match", LINEN);
    gameng_text(g, 440, 58, "Move", LINEN);
    gameng_number(g, 490, 58, (int)(1 + eng->moves / 2), LINEN);
    gameng_text(g, 440, 88, eng->result ? "Game over"
                            : c->state.side > 0 ? "White to move" : "Black to move", LINEN);
    if (c->state.check)
        gameng_text_bold(g, 440, 110, "Check", 0xffcb57);
    if (c->promo_target) {
        gameng_text(g, 440, 132, "Promote to:", LINEN);
        for (int i = 0; i < 4; i++) {
            int y = 150 + 46 * i;
            gameng_fill(g, 439, y, 143, 44, 0xf5ce96);
            gameng_bevel(g, 439, y, 143, 44, LINEN, INK);
            draw_piece(g, 444, y + 6, c->state.side * promotions[i]);
            gameng_text(g, 492, y + 14, piece_name[promotions[i]], INK);
        }
    } else if (c->state.from >= 0) {
        char last[6] = {
            (char)('a' + c->state.from % 8), (char)('8' - c->state.from / 8), '-',
            (char)('a' + c->state.to % 8), (char)('8' - c->state.to / 8), 0
        };
        gameng_text(g, 440, 167, "Last move", LINEN);
        gameng_text(g, 440, 189, last, LINEN);
    }
}

static const gameng_config_t chess_config = {
    .title = "Chess",
    .tip = "Two players. Click a piece, then a marked square",
    .rules = {
        "White moves first. Select a piece to see moves.",
        "Move the king two squares to castle. Select a",
        "promotion piece on the right. U takes back a ply."
    },
    .width = TW,
    .height = TH,
    .background = FELT,
    .vsync = true,
    .enable_undo = true,
    .enable_drag = true,
    .on_init = chess_init,
    .on_draw = chess_draw,
    .on_click = chess_click,
    .on_key = chess_key,
    .on_undo = chess_undo,
};

#ifndef GAMENG_TEST_NO_MAIN
int main(void)
{
    static chess_game_t state;
    return gameng_run(&chess_config, &state);
}
#endif
