#include "table.h"

static tiles_t *const rack = &pos.tiles;
static int removed[2], matching_face;

/* Three aligned terraces. Only the exposed left/right ends can be lifted. */
static int tile_x(int i) { return i < 96 ? i%12 : i < 136 ? 2+(i-96)%8 : 4+(i-136)%4; }
static int tile_y(int i) { return i < 96 ? i/12 : i < 136 ? 1+(i-96)/8 : 3+(i-136)/4; }
static int layer(int i) { return (i >= 96)+(i >= 136); }
static int left_edge(int i) { return 76+tile_x(i)*38-layer(i)*5; }
static int top_edge(int i) { return 24+tile_y(i)*42-layer(i)*6; }

static bool free_tile(int i)
{
    if (!rack->tile[i])
        return false;
    int x = tile_x(i), y = tile_y(i), z = layer(i);
    if (z == 0 && x >= 2 && x < 10 && y >= 1 && y < 6 && rack->tile[96+(y-1)*8+x-2])
        return false;
    if (z < 2 && x >= 4 && x < 8 && y >= 3 && y < 5 && rack->tile[136+(y-3)*4+x-4])
        return false;
    return x == z*2 || x == 11-z*2 || !rack->tile[i-1] || !rack->tile[i+1];
}

static bool hint(bool select)
{
    int seen[37] = {0};
    for (int i = 0; i < 144; i++)
        if (free_tile(i)) {
            int face = rack->tile[i];
            if (seen[face]) {
                if (select) {
                    selected = seen[face]-1;
                    offset = i;
                }
                return true;
            }
            seen[face] = i+1;
        }
    return false;
}

static void tiles_init(void)
{
    /* Construct a solution: pick two exposed ends in random rows, then
     * work inward. Finish an entire terrace before touching the next one. */
    uint8_t pairs[72];
    for (int i = 0; i < 72; i++)
        pairs[i] = 1+i/2;
    shuffle(pairs, 72);
    int k = 0;
    for (int z = 2; z >= 0; z--) {
        int w = 12-4*z, h = z == 2 ? 2 : z == 1 ? 5 : 8;
        int base = z == 2 ? 136 : z == 1 ? 96 : 0;
        uint8_t order[96], left[8], right[8];
        for (int row = 0; row < h; row++) {
            left[row] = base+row*w;
            right[row] = left[row]+w-1;
            memset(order+row*w, row, w);
        }
        shuffle(order, w*h);
        for (int i = 0; i < w*h; i++) {
            int row = order[i];
            int index = random_below(2) ? left[row]++ : right[row]--;
            rack->tile[index] = pairs[k++/2];
        }
    }
    rack->remaining = 144;
    offset = -1;
}

static void remix(void)
{
    uint8_t a[144], where[144];
    int n = 0, first = -1, second = -1;
    for (int i = 0; i < 144; i++)
        if (rack->tile[i]) {
            if (free_tile(i)) {
                second = first;
                first = n;
            }
            where[n] = i;
            a[n++] = rack->tile[i];
        }
    remember();
    shuffle(a, n);
    if (second < 0) {
        /* A final vertical stack has no pair of open ends. Spread the
         * survivors over the base before shuffling. */
        memset(rack->tile, 0, sizeof(rack->tile));
        for (int i = 0; i < n; i++)
            where[i] = i;
        first = 0;
        second = min(11, n-1);
    }
    for (int i = 0; i < n; i++)
        if (i != first && a[i] == a[first]) {
            a[i] = a[second];
            a[second] = a[first];
            break;
        }
    for (int i = 0; i < n; i++)
        rack->tile[where[i]] = a[i];
    offset = -1;
    matching_face = 0;
    feedback(SHUFFLE, 5);
}

static void pick_tile(int i)
{
    offset = -1;
    if (!free_tile(i)) {
        message = "Blocked. Choose a tile with an open side and no tile above.";
        return;
    }
    message = NULL;
    if (selected == i)
        selected = -1;
    else if (selected >= 0 && rack->tile[selected] == rack->tile[i]) {
        int old = selected;
        removed[0] = old;
        removed[1] = i;
        matching_face = rack->tile[i];
        remember();
        rack->tile[i] = rack->tile[old] = 0;
        rack->remaining -= 2;
        if (!rack->remaining)
            pos.result = "All pairs cleared!  F2 for a new board";
        else if (!hint(false))
            message = "No open pair. Press S to shuffle.";
        feedback(pos.result ? WIN : PAIR, 7);
    } else {
        selected = i;
        feedback(PICK_UP, 0);
    }
}

static void tile(canvas_t *c, int x, int y, int face, bool marked)
{
    if (!visible(c, x, y, 39, 46))
        return;
    ciel_canvas_fill(c, x+1, y+1, 38, 45, 0x043a2e);
    ciel_canvas_fill(c, x, y+4, 37, 40, 0xc79d54);
    ciel_canvas_fill(c, x, y, 37, 40, marked ? 0xffdf75 : 0xfff6d6);
    relief(c, x, y, 37, 40, 0xffffff, 0x796838);
    if (marked)
        ciel_canvas_frame(c, x+1, y+1, 35, 38, 0xb54512);
    int group = (face-1)/9, rank = (face-1)%9+1;
    unsigned ink = group == 0 ? 0x184491 : group == 1 ? 0x007443 : 0xb22624;
    if (group == 3) {
        const char *symbols[] = {"E","S","W","N","R","G","B","Sun","Ice"};
        const char *s = symbols[rank-1];
        ink = rank <= 4 ? INK : rank == 6 ? 0x008542 : rank == 7 ? 0x214494 : 0xad2921;
        ciel_canvas_frame(c, x+4, y+5, 29, 30, ink);
        label(c, x+18-4*(int)strlen(s), y+12, s, ink);
    } else {
        number(c, x+3, y+1, rank, ink);
        for (int j = 0; j < rank; j++) {
            int u = x+14+(j%3)*8, v = y+12+(j/3)*10;
            if (group == 0) {
                dot(c, u, v, 3, ink);
                dot(c, u, v, 1, 0xffeaa0);
            } else if (group == 1) {
                ciel_canvas_fill(c, u-2, v-4, 4, 8, ink);
                ciel_canvas_fill(c, u-2, v, 4, 1, 0x83d882);
            } else {
                for (int d = -3; d <= 3; d++)
                    ciel_canvas_fill(c, u-3+magnitude(d), v+d, 7-2*magnitude(d), 1, ink);
            }
        }
    }
}

static void tiles_key(unsigned k)
{
    if (pos.result)
        return;
    if (k == 's')
        remix();
    if (k == 'h') {
        message = hint(true) ? "Matching pair highlighted" : "No open pair. Press S to shuffle.";
        feedback(HINT, 0);
    }
}

static void tiles_click(int x, int y, bool right)
{
    (void)right;
    for (int i = 143; i >= 0; i--)
        if (rack->tile[i] && inside(x, y, left_edge(i), top_edge(i), 37, 42)) {
            pick_tile(i);
            return;
        }
    selected = offset = -1;
}

static void tiles_draw(canvas_t *c)
{
    for (int i = 0; i < 144; i++)
        if (rack->tile[i]) {
            int shift = frames_left && !matching_face ? slide(tile_y(i)%2 ? 26 : -26, 0) : 0;
            tile(c, left_edge(i)+shift, top_edge(i),
                 rack->tile[i], selected == i || (selected >= 0 && offset == i));
        }
    if (frames_left && matching_face)
        for (int k = 0; k < 2; k++) {
            int i = removed[k];
            int x = slide(left_edge(i), TW/2-38+k*38);
            int y = slide(top_edge(i), TH/2-24);
            tile(c, x, y, matching_face, true);
        }
    label(c, 237, 368, "Pairs left:", LINEN);
    number(c, 336, 368, rack->remaining/2, LINEN);
}

const board_t board = {
    .name = "Mahjong", .kind = TILES,
    .tip = "Match free tiles. H: hint   S: shuffle   U: undo",
    .rules = {"Find pairs with matching faces. A free tile has",
              "nothing on top and an open left or right edge.",
              "H shows a match. S shuffles the remaining tiles."},
    .key = tiles_key,
    .init = tiles_init, .draw = tiles_draw, .click = tiles_click
};
