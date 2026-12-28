#include "table.h"
#include "deck.h"

enum { CELL = 10, HOME_PILE = 14, WASTE = 18, STOCK, CW = 52, CH = 72, TOP = 92 };
static cards_t *const t = &pos.cards;
static struct {
    int x, y, dst, count;
} flight;

static int column_x(int i);
static int upper_x(int i);
static int spacing(int pile);
static int columns(void) { return mode == KLONDIKE ? 7 : mode == SPIDER ? 10 : 8; }
static int rank(int card) { return (card-1)%13+1; }
static int suit(int card) { return (card-1)/13; }
static int start_of(int pile)
{
    int n = 0;
    for (int i = 0; i < pile; i++)
        n += t->count[i];
    return n;
}

static int card_at(int pile, int index)
{
    if (pile == WASTE)
        return t->discarded ? t->waste[t->discarded-1] : 0;
    if (pile >= HOME_PILE)
        return t->foundation[pile-HOME_PILE];
    if (pile >= CELL)
        return t->cells[pile-CELL];
    return index < 0 || index >= t->count[pile] ? 0 : t->cards[start_of(pile)+index];
}

static int last(int pile) { return pile < CELL ? t->count[pile]-1 : 0; }

static int pile_x(int pile)
{
    if (pile == STOCK || pile == WASTE)
        return upper_x(pile == WASTE);
    return pile < CELL ? column_x(pile) : upper_x(pile-CELL);
}

static void fly(int src, int first, int dst, int n)
{
    flight.x = pile_x(src);
    flight.y = src < CELL ? TOP+spacing(src)*first : 9;
    flight.dst = dst;
    flight.count = n;
}

static void push(int pile, uint8_t card)
{
    if (pile >= HOME_PILE)
        t->foundation[pile-HOME_PILE] = card;
    else if (pile >= CELL)
        t->cells[pile-CELL] = card;
    else {
        int end = start_of(pile+1);
        memmove(t->cards+end+1, t->cards+end, start_of(columns())-end);
        t->cards[end] = card;
        t->count[pile]++;
    }
}

static void remove_run(int pile, int n)
{
    if (pile == WASTE)
        t->discarded--;
    else if (pile >= HOME_PILE) {
        uint8_t *card = &t->foundation[pile-HOME_PILE];
        *card = rank(*card) == 1 ? 0 : *card-1;
    } else if (pile >= CELL)
        t->cells[pile-CELL] = 0;
    else {
        int end = start_of(pile+1);
        memmove(t->cards+end-n, t->cards+end, start_of(columns())-end);
        t->count[pile] -= n;
        if (t->count[pile] && t->count[pile] == t->hidden[pile])
            t->hidden[pile]--;
    }
}

void cards_init(void)
{
    int suits = mode == SPIDER ? 1<<option : 4;
    t->stock = mode == SPIDER ? 104 : 52;
    for (int i = 0; i < t->stock; i++)
        t->deck[i] = 1+i%(suits*13);
    shuffle(t->deck, t->stock);
    for (int i = 0; i < columns(); i++) {
        int n = mode == KLONDIKE ? i+1 : mode == SPIDER ? 5+(i<4) : 6+(i<4);
        for (int j = 0; j < n; j++)
            push(i, t->deck[--t->stock]);
        t->hidden[i] = mode == FREECELL ? 0 : n-1;
    }
}

static bool ordered(int pile, int first)
{
    if (first < 0 || !card_at(pile, first))
        return false;
    if (pile >= CELL)
        return true;
    if (first < t->hidden[pile])
        return false;
    for (int i = first; i < last(pile); i++) {
        int a = card_at(pile, i), b = card_at(pile, i+1);
        if (rank(a) != rank(b)+1)
            return false;
        if (mode == SPIDER ? suit(a) != suit(b) : (suit(a)&1) == (suit(b)&1))
            return false;
    }
    return true;
}

static void complete(void)
{
    if (mode == SPIDER) {
        for (int i = 0; i < 10; i++)
            while (ordered(i, last(i)-12)) {
                remove_run(i, 13);
                t->runs++;
            }
        if (t->runs < 8)
            return;
    } else {
        for (int i = 0; i < 4; i++)
            if (!t->foundation[i] || rank(t->foundation[i]) != 13)
                return;
    }
    pos.result = "All cards cleared!  F2 for another deal";
}

static bool transfer(int src, int first, int dst)
{
    if (src == dst || !ordered(src, first) || dst == WASTE)
        return false;
    int n = last(src)-first+1, card = card_at(src, first), top = card_at(dst, last(dst));
    if (dst >= HOME_PILE) {
        if (mode == SPIDER || n != 1 || suit(card) != dst-HOME_PILE ||
            rank(card) != (top ? rank(top)+1 : 1))
            return false;
    } else if (dst >= CELL) {
        if (mode != FREECELL || top || n != 1)
            return false;
    } else {
        if (top && (rank(top) != rank(card)+1 ||
            (mode != SPIDER && (suit(top)&1) == (suit(card)&1))))
            return false;
        if (!top && mode == KLONDIKE && rank(card) != 13)
            return false;
        if (mode == FREECELL) {
            /* The destination is not available as temporary storage. */
            int limit = 1;
            for (int i = 0; i < 4; i++)
                limit += !t->cells[i];
            for (int i = 0; i < 8; i++)
                if (i != dst && !t->count[i])
                    limit *= 2;
            if (n > limit)
                return false;
        }
    }
    uint8_t run[13];
    for (int i = 0; i < n; i++)
        run[i] = card_at(src, first+i);
    fly(src, first, dst, n);
    remember();
    int runs = t->runs;
    remove_run(src, n);
    for (int i = 0; i < n; i++)
        push(dst, run[i]);
    complete();
    bool finished = runs != t->runs;
    feedback(pos.result ? WIN : finished || dst >= HOME_PILE ? FOUNDATION : PUT_DOWN,
             finished ? 0 : 5);
    return true;
}

static void draw_stock(void)
{
    if (mode == KLONDIKE && (t->stock || t->discarded)) {
        remember();
        if (t->stock) {
            fly(STOCK, 0, WASTE, 1);
            t->waste[t->discarded++] = t->deck[--t->stock];
            feedback(DRAW, 5);
        } else {
            while (t->discarded)
                t->deck[t->stock++] = t->waste[--t->discarded];
            feedback(SHUFFLE, 0);
        }
    } else if (mode == SPIDER && t->stock) {
        for (int i = 0; i < 10; i++)
            if (!t->count[i]) {
                message = "Fill all columns before dealing.";
                return;
            }
        remember();
        int runs = t->runs;
        for (int i = 0; i < 10; i++)
            push(i, t->deck[--t->stock]);
        complete();
        fly(STOCK, 0, STOCK, 1);
        feedback(pos.result ? WIN : runs != t->runs ? FOUNDATION : FAN, runs == t->runs ? 7 : 0);
    }
}

static int column_x(int i) { return TW*(2*i+1)/(2*columns())-CW/2; }
static int upper_x(int i) { return 12+i*72+(i >= 4 ? 28 : 0); }
static int spacing(int pile) { return min(21, (TH-TOP-CH-5)/max(1,last(pile))); }

static int locate(int x, int y, int *index)
{
    *index = 0;
    for (int i = 0; i < 8; i++)
        if (inside(x, y, upper_x(i), 9, CW, CH)) {
            if (mode == FREECELL)
                return CELL+i;
            if (!i)
                return STOCK;
            if (mode == KLONDIKE && (i == 1 || i >= 4))
                return i == 1 ? WASTE : CELL+i;
        }
    for (int i = 0; i < columns(); i++) {
        int step = spacing(i);
        if (inside(x, y, column_x(i), TOP, CW, CH+max(0,last(i))*step)) {
            *index = min(last(i), (y-TOP)/step);
            return i;
        }
    }
    return -1;
}

void cards_click(int x, int y, bool right)
{
    int index, pile = locate(x, y, &index);
    message = NULL;
    if (pile < 0 || pile == STOCK) {
        selected = -1;
        if (pile == STOCK)
            draw_stock();
        return;
    }
    if (right) {
        selected = -1;
        int card = card_at(pile, last(pile));
        if (card && mode != SPIDER && !transfer(pile, last(pile), HOME_PILE+suit(card)))
            message = "That card cannot go to its foundation yet.";
        return;
    }
    if (selected >= 0) {
        if (transfer(selected, offset, pile))
            return;
        if (selected == pile && offset == index) {
            selected = -1;
            return;
        }
        message = "Cannot move there. Select another card or destination.";
    }
    if (ordered(pile, index)) {
        selected = pile;
        offset = index;
        feedback(PICK_UP, 0);
    }
}

static void pip(canvas_t *c, int x, int y, int s, int scale, unsigned ink)
{
    static const uint16_t masks[4][11] = {
        {0x020,0x070,0x0f8,0x1fc,0x3fe,0x7ff,0x7ff,0x376,0x020,0x070,0x0f8},
        {0x000,0x18c,0x3de,0x7ff,0x7ff,0x3fe,0x1fc,0x0f8,0x070,0x020,0x000},
        {0x070,0x0f8,0x0f8,0x070,0x326,0x7ff,0x7ff,0x376,0x020,0x070,0x0f8},
        {0x020,0x070,0x070,0x0f8,0x1fc,0x3fe,0x1fc,0x0f8,0x070,0x070,0x020}
    };
    bool inverted = scale < 0;
    scale = magnitude(scale);
    for (int j = 0; j < 11; j++)
        for (int i = 0; i < 11; i++)
            if (masks[s][inverted ? 10-j : j]&(1<<i))
                ciel_canvas_fill(c, x+i*scale, y+j*scale, scale, scale, ink);
}

static void spot(canvas_t *c, int x, int y, int s, bool inverted, unsigned ink)
{
    static const uint16_t masks[][9] = {
        {0x010,0x038,0x07c,0x0fe,0x1ff,0x1ff,0x0d6,0x010,0x038},
        {0x000,0x0c6,0x1ef,0x1ff,0x1ff,0x0fe,0x07c,0x038,0x010},
        {0x038,0x07c,0x07c,0x038,0x1d7,0x1ff,0x0d6,0x010,0x038},
        {0x010,0x038,0x07c,0x07c,0x0fe,0x07c,0x07c,0x038,0x010}
    };
    for (int j = 0; j < 9; j++)
        for (int i = 0; i < 9; i++)
            if (masks[s][inverted ? 8-j : j]&(1<<i))
                ciel_canvas_fill(c, x+i, y+j, 1, 1, ink);
}

static void court(canvas_t *c, int x, int y, int r, int s)
{
    static const unsigned dye[] = {
        ['K'] = 0x171729, ['W'] = 0xfffff6, ['Y'] = 0xffca27,
        ['R'] = 0xcc1527, ['B'] = 0x184093, ['G'] = 0x008450,
        ['F'] = 0xffdeb2, ['S'] = 0xe69767
    };
    ciel_canvas_frame(c, x+7, y+14, 38, 44, INK);
    for (int j = 0; j < 42; j++) {
        if (y+15+j < c->ty || y+15+j >= c->ty+c->height)
            continue;
        const char *row = courts[r-11][j < 21 ? j : 41-j];
        for (int i = 0; i < 36; i++) {
            int px = x+8+i;
            if (px < c->tx || px >= c->tx+c->width)
                continue;
            unsigned char index = row[(j >= 21) ^ (s >= 2) ? 35-i : i];
            if (index == '.')
                continue;
            if (!(s&1) && j >= 17 && j < 25 && (index == 'B' || index == 'R'))
                index = index == 'B' ? 'R' : 'B';
            c->tile[(y+15+j-c->ty)*c->width+px-c->tx] = dye[index];
        }
    }
}

static void indices(canvas_t *c, int x, int y, int r, unsigned ink)
{
    for (int j = 0; j < 10; j++)
        for (int i = 0; i < (r == 10 ? 12 : 7); i++) {
            int glyph = r == 10 && i >= 5 ? 0 : r;
            int bit = glyph ? 6-i : 11-i;
            if (ranks[glyph][j]&(1<<bit)) {
                ciel_canvas_fill(c, x+4+i, y+3+j, 1, 1, ink);
                ciel_canvas_fill(c, x+CW-5-i, y+CH-4-j, 1, 1, ink);
            }
        }
}

static void draw_card(canvas_t *c, int x, int y, int card, bool active)
{
    if (!visible(c, x, y, CW, CH))
        return;
    if (!card) {
        relief(c, x, y, CW, CH, 0x01432e, 0x42936d);
        return;
    }
    unsigned paper = active ? 0xffe28d : 0xfffdf5;
    ciel_canvas_fill(c, x+1, y, CW-2, CH, INK);
    ciel_canvas_fill(c, x, y+1, CW, CH-2, INK);
    ciel_canvas_fill(c, x+1, y+1, CW-2, CH-2, paper);
    if (card < 0) {
        ciel_canvas_fill(c, x+4, y+4, CW-8, CH-8, 0x16448b);
        for (int j = 6; j < CH-5; j += 3)
            for (int i = 6+j%2*3; i < CW-5; i += 6)
                ciel_canvas_fill(c, x+i, y+j, 2, 2, 0x94caff);
        ciel_canvas_frame(c, x+7, y+7, CW-14, CH-14, 0xe2e7ff);
        return;
    }
    int s = suit(card), r = rank(card);
    unsigned ink = s&1 ? 0xc61f2b : INK;
    indices(c, x, y, r, ink);
    pip(c, x+18, y+2, s, 1, ink);
    pip(c, x+23, y+59, s, -1, ink);
    if (r > 10)
        court(c, x, y, r, s);
    else if (r == 1)
        pip(c, x+15, y+25, s, 2, ink);
    else {
        if (r > 3) {
            int rows = r <= 5 ? 2 : r <= 8 ? 3 : 4;
            for (int i = 0; i < rows; i++) {
                int v = y+15+i*33/(rows-1);
                spot(c, x+8, v, s, v >= y+36, ink);
                spot(c, x+35, v, s, v >= y+36, ink);
            }
        }
        if (r <= 3 || r == 8 || r == 10) {
            spot(c, x+21, y+18, s, false, ink);
            spot(c, x+21, y+45, s, true, ink);
        }
        if (r%2)
            spot(c, x+21, y+(r == 7 ? 23 : 31), s, false, ink);
    }
}

void cards_draw(canvas_t *c)
{
    int dst = frames_left ? flight.dst : -1;
    bool fan = dst == STOCK;
    if (mode != FREECELL)
        draw_card(c, upper_x(0), 9, t->stock ? -1 : 0, false);
    if (mode == KLONDIKE) {
        int waste = dst == WASTE ? (t->discarded > 1 ? t->waste[t->discarded-2] : 0) : card_at(WASTE, 0);
        draw_card(c, upper_x(1), 9, waste, selected == WASTE);
        if (!t->stock)
            label(c, 15, 36, "Again", LINEN);
    }
    if (mode == SPIDER) {
        label(c, 80, 20, "Deals:", LINEN);
        number(c, 140, 20, t->stock/10, LINEN);
        label(c, 80, 46, "Runs:", LINEN);
        number(c, 140, 46, t->runs, LINEN);
        for (int i = 0; i < t->runs; i++)
            draw_card(c, 210+i*47, 9, 13, false);
    } else {
        for (int i = mode == FREECELL ? 0 : 4; i < 8; i++) {
            int card = card_at(CELL+i, 0);
            if (dst == CELL+i)
                card = i >= 4 && rank(card) > 1 ? card-1 : 0;
            draw_card(c, upper_x(i), 9, card, selected == CELL+i);
            if (i >= 4 && !card)
                pip(c, upper_x(i)+15, 34, i-4, 2, 0x64ae83);
        }
    }
    for (int i = 0; i < columns(); i++) {
        int x = column_x(i), step = spacing(i);
        int n = t->count[i] - (fan || dst == i ? flight.count : 0);
        if (!n)
            draw_card(c, x, TOP, 0, false);
        for (int j = 0; j < n; j++)
            draw_card(c, x, TOP+j*step, j < t->hidden[i] ? -1 : card_at(i, j),
                      selected == i && j >= offset);
    }
    if (frames_left) {
        for (int i = 0; i < (fan ? columns() : 1); i++) {
            int pile = fan ? i : dst;
            int first = last(pile)-flight.count+1;
            int step = pile < CELL ? spacing(pile) : 0;
            int x = slide(flight.x, pile_x(pile));
            int y = slide(flight.y, step ? TOP+first*step : 9);
            for (int j = 0; j < flight.count; j++)
                draw_card(c, x, y+j*step, card_at(pile, first+j), false);
        }
    }
}
