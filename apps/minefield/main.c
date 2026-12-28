#include "table.h"

enum { MINE = 16, FLAG = 32, OPEN = 64 };
static mines_t *const field = &pos.mines;
static uint8_t previous[480];
static int origin;

static int around(int index, int out[8])
{
    int n = 0, w = field->w, x = index%w, y = index/w;
    for (int j = max(0, y-1); j <= min(field->h-1, y+1); j++)
        for (int i = max(0, x-1); i <= min(w-1, x+1); i++)
            if (j*w+i != index)
                out[n++] = j*w+i;
    return n;
}

static void scatter(int safe)
{
    int neighbor[8], remaining = field->count;
    while (remaining) {
        int k = random_below(field->w*field->h);
        if ((field->grid[k]&MINE) || (magnitude(k%field->w-safe%field->w) <= 1 &&
            magnitude(k/field->w-safe/field->w) <= 1))
            continue;
        field->grid[k] |= MINE;
        int n = around(k, neighbor);
        for (int i = 0; i < n; i++)
            field->grid[neighbor[i]]++;
        remaining--;
    }
}

static void uncover(int k)
{
    uint8_t *a = field->grid;
    if ((a[k]&FLAG) || pos.result)
        return;
    if (a[k]&MINE) {
        field->hit = k;
        pos.result = "Mine hit!  F2 for a new field";
        return;
    }
    /* Mark when enqueued so every square occupies at most one slot. */
    uint16_t queue[480];
    int n = 1;
    a[k] |= OPEN;
    queue[0] = k;
    for (int i = 0; i < n; i++) {
        if (a[queue[i]]&15)
            continue;
        int near[8], count = around(queue[i], near);
        for (int j = 0; j < count; j++)
            if (!(a[near[j]]&(FLAG|OPEN))) {
                a[near[j]] |= OPEN;
                queue[n++] = near[j];
            }
    }
    field->opened += n;
    if (field->opened+field->count == field->w*field->h)
        pos.result = "Field cleared!  F2 for a new field";
}

static void dig(int k, bool right)
{
    uint8_t *a = field->grid;
    if (right) {
        if (!(a[k]&OPEN)) {
            a[k] ^= FLAG;
            field->flags += a[k]&FLAG ? 1 : -1;
        }
    } else if (a[k]&OPEN) {
        int nearby[8], count = around(k, nearby), flags = 0;
        for (int i = 0; i < count; i++)
            flags += !!(a[nearby[i]]&FLAG);
        if (flags == (a[k]&15))
            for (int i = 0; i < count; i++)
                if (!(a[nearby[i]]&OPEN))
                    uncover(nearby[i]);
    } else if (!(a[k]&FLAG)) {
        if (!field->opened)
            scatter(k);
        uncover(k);
    }
}

static void mine_square(canvas_t *c, int x, int y, int size, int cell, bool hit)
{
    static const unsigned colors[] = {0,0x123cbb,0x087438,0xb82621,0x282472,0x882619,
                                      0x096b79,0x181818,0x51515a};
    int u = x+size/2, v = y+size/2;
    bool show = pos.result && mode == MINES;
    ciel_canvas_fill(c, x, y, size, size, hit ? 0xf36048 : 0xc4c9cf);
    if (cell&OPEN) {
        ciel_canvas_frame(c, x, y, size, size, 0xa6acb5);
        if (cell&15)
            number(c, u-4, v-8, cell&15, colors[cell&15]);
    } else if ((show || hit) && (cell&MINE)) {
        for (int i = -6; i <= 6; i++) {
            ciel_canvas_fill(c, u+i, v+i, 1, 1, INK);
            ciel_canvas_fill(c, u-i, v+i, 1, 1, INK);
        }
        ciel_canvas_fill(c, u-7, v, 15, 1, INK);
        ciel_canvas_fill(c, u, v-7, 1, 15, INK);
        dot(c, u, v, 5, INK);
        dot(c, u-2, v-2, 1, 0xffffff);
    } else {
        relief(c, x, y, size, size, 0xffffff, 0x525961);
        relief(c, x+1, y+1, size-2, size-2, 0xeef3fa, 0x888c94);
        if (cell&FLAG) {
            ciel_canvas_fill(c, u+2, v-7, 2, 13, INK);
            ciel_canvas_fill(c, u-4, v+5, 11, 2, INK);
            for (int i = 0; i < 7; i++)
                ciel_canvas_fill(c, u-6+magnitude(i-3)*2, v-7+i, 8-magnitude(i-3)*2, 1, 0xdb1120);
            if (show)
                label(c, u-4, v-7, "X", INK);
        }
    }
}

static int square_size(void) { return option == 0 ? 32 : option == 1 ? 21 : 19; }

static void mines_init(void)
{
    field->w = option == 0 ? 9 : option == 1 ? 16 : 30;
    field->h = option ? 16 : 9;
    field->count = option == 0 ? 10 : option == 1 ? 40 : 99;
    field->hit = -1;
}

static void mines_click(int x, int y, bool right)
{
    int s = square_size(), w = field->w*s, h = field->h*s;
    x -= (TW-w)/2;
    y -= (TH+36-h)/2;
    if (pos.result || !inside(x, y, 0, 0, w, h))
        return;
    int k = y/s*field->w+x/s;
    memcpy(previous, field->grid, sizeof(previous));
    int opened = field->opened, flags = field->flags;
    dig(k, right);
    origin = k;
    if (field->hit >= 0)
        feedback(BLAST, 7);
    else if (field->opened > opened)
        feedback(pos.result ? WIN : REVEAL, field->opened > opened+1 ? 7 : 0);
    else if (field->flags != flags)
        feedback(MARK, 0);
    else
        feedback(SILENCE, 0);
}

static void mines_draw(canvas_t *c)
{
    int s = square_size(), w = field->w*s, h = field->h*s;
    int x = (TW-w)/2, y = (TH+36-h)/2;
    ciel_canvas_fill(c, x-6, y-36, w+12, h+42, 0xc4c9cf);
    relief(c, x-6, y-36, w+12, h+42, 0xffffff, 0x50535a);
    label(c, x+4, y-26, "Mines", INK);
    label(c, x+w-118, y-26, "Cleared", INK);
    number(c, x+58, y-26, field->count-field->flags, 0x921619);
    number(c, x+w-48, y-26, field->opened, INK);
    for (int j = 0; j < field->h; j++)
        for (int i = 0; i < field->w; i++) {
            int k = j*field->w+i;
            if (!visible(c, x+i*s, y+j*s, s, s))
                continue;
            int cell = field->grid[k];
            if (frames_left && field->hit < 0 && !(previous[k]&OPEN)) {
                int d = max(magnitude(origin%field->w-i), magnitude(origin/field->w-j));
                if (d > slide(0, field->w))
                    cell = previous[k];
            }
            mine_square(c, x+i*s, y+j*s, s, cell, k == field->hit);
            if (k == field->hit && frames_left)
                dot(c, x+i*s+s/2, y+j*s+s/2, frames_left*s/15, frames_left > 3 ? 0xffd13b : 0xff5e0a);
        }
}

const board_t board = {
    .name = "Minefield", .kind = MINES,
    .tip = "Left: uncover   Right: flag   Number: open neighbors",
    .rules = {"Clear every safe square. The first click is safe.",
              "Numbers count the mines touching that square.",
              "Right-click a suspected mine to flag or unflag it."},
    .options = {"Small - 10 mines", "Medium - 40 mines", "Large - 99 mines"},
    .init = mines_init, .draw = mines_draw, .click = mines_click
};
