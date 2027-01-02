#include "arcade.h"
#include <ciel/string.h>

const game_t game = {
    "Snowfall", "Korobeiniki - Night train", "Up/Z: rotate. Down/Space: drop.",
    "Fill rows. Twist into tight gaps.", 368, 396, true, NULL, false
};

enum { W = 11, H = 18, CELLS = W*H, ROW_TARGET = 6, SHAPES = 7, BLOCKS = 4 };
typedef struct { int x, y; } crystal_t;
typedef struct { crystal_t cell[BLOCKS]; unsigned color; } cluster_t;
static const cluster_t shapes[SHAPES] = {
    {{{-1,0},{0,0},{1,0},{2,0}}, 1},
    {{{0,0},{1,0},{0,1},{1,1}}, 2},
    {{{-1,0},{0,0},{1,0},{0,1}}, 3},
    {{{-1,0},{0,0},{1,0},{-1,1}}, 4},
    {{{-1,0},{0,0},{1,0},{1,1}}, 5},
    {{{-1,1},{0,1},{0,0},{1,0}}, 6},
    {{{-1,0},{0,0},{0,1},{1,1}}, 7}
};
static uint8_t ice[CELLS];
static cluster_t piece, next;
static int x, y, timer, combo, lines, grounded, resets, repeat, held_dir;
static unsigned bag[SHAPES], left, last_bonus;
static const char *last_move;
static bool turned;
enum { ENTRY_TICKS = 5, SOFT_TICKS = 2, SOFT_LOCK_TICKS = 2, LOCK_TICKS = 12, MAX_RESETS = 8 };
/* Store shape indices, not RGB values: the whole well changes season. */
static const unsigned palettes[][8] = {
    {0x08142c,0x3bd1d5,0xf6bf38,0x975add,0x3476e4,0xf5773b,0x55c466,0xd83a65},
    {0x27132e,0xfdad55,0xf76173,0x48dcca,0xc278f7,0xffdb6a,0x718df6,0xda4596},
    {0x05231f,0x9fdf49,0xff9335,0x4288ff,0x26c791,0xf25967,0xe5c945,0x9e74ea},
    {0x201427,0xf872ab,0x96b9fa,0xefbb5c,0x9d79de,0x57ce9c,0xe74b57,0x48beda},
    {0x111635,0x8a8bff,0x66dcff,0xff8091,0x22bc95,0xffb742,0xc754c8,0xd7e865}
};

static unsigned tint(unsigned index)
{
    return palettes[(level-1)%5][index];
}

static cluster_t generate(void)
{
    if (!left) {
        for (unsigned i = 0; i < SHAPES; i++)
            bag[i] = i;
        left = SHAPES;
    }
    unsigned pick = roll(left), shape = bag[pick];
    bag[pick] = bag[--left];
    return shapes[shape];
}

static bool fits(const cluster_t *p, int at, int row)
{
    for (int i = 0; i < BLOCKS; i++) {
        const crystal_t *b = p->cell+i;
        int u = at+b->x, v = row+b->y;
        if (u < 0 || u >= W || v < 0 || v >= H || ice[v*W+u])
            return false;
    }
    return true;
}

static void spawn(void)
{
    piece = next;
    next = generate();
    x = W/2;
    y = 0;
    turned = false;
    /* Only delay automatic gravity. Fresh key edges work immediately, but
     * a direction held through the previous lock belongs to the old piece. */
    clear_motion();
    timer = -ENTRY_TICKS;
    grounded = resets = repeat = held_dir = 0;
    if (!fits(&piece, x, y))
        state = LOST;
}

void game_reset(void)
{
    memset(ice, 0, sizeof(ice));
    left = combo = lines = last_bonus = 0;
    last_move = "";
    strcpy(status, "Level 1");
    next = generate();
    spawn();
}

/* Compact whole rows, including their holes. Colour never removes ice. */
static int melt(void)
{
    int dest = H;
    for (int row = H-1; row >= 0; row--) {
        int j = 0;
        while (j < W && ice[row*W+j])
            j++;
        if (j == W)
            continue;
        if (--dest != row)
            memcpy(ice+dest*W, ice+row*W, W);
    }
    memset(ice, 0, dest*W);
    return dest;
}

static void lock(void)
{
    /* A twist is a rotation into a pocket, not a free spin on the floor. */
    bool twist = turned && !fits(&piece, x-1, y) && !fits(&piece, x+1, y) &&
                 !fits(&piece, x, y-1);
    for (int i = 0; i < BLOCKS; i++) {
        crystal_t a = piece.cell[i];
        ice[(y+a.y)*W+x+a.x] = piece.color;
    }
    int count = melt();
    combo = count ? combo+1 : 0;
    if (count || twist) {
        static const char *names[] = {"", "Single", "Double", "Triple", "Blizzard"};
        last_move = twist ? "Ice twist" : names[count];
        last_bonus = level*(count*(count+1)*50 + (twist ? 150*(count+1) : 0) +
                            (combo > 1 ? 60*(combo-1) : 0));
        score += last_bonus;
    }
    lines += count;
    unsigned previous = level;
    level = 1+lines/ROW_TARGET;
    ciel_u32(status+6, level);
    cue(level != previous ? VICTORY : twist || combo > 1 ? CASCADE : count ? CLEAR : LAND);
    spawn();
}

static bool adjust(cluster_t p, int u, int row)
{
    if (!fits(&p, u, row))
        return false;
    if (grounded && !lowering() && resets < MAX_RESETS) {
        grounded = 0;
        resets++;
    }
    x = u;
    y = row;
    piece = p;
    return true;
}

void game_key(unsigned key)
{
    bool changed = false;
    if (key == CIEL_KEY_UP || key == 'w' || key == 'z' || key == 'x') {
        if (piece.color == 2)
            return;
        int sign = key == 'z' ? -1 : 1;
        cluster_t rotated = piece;
        int shift = 0;
        for (int i = 0; i < BLOCKS; i++) {
            rotated.cell[i].x = -sign*piece.cell[i].y;
            rotated.cell[i].y = sign*piece.cell[i].x;
            shift = larger(shift, -y-rotated.cell[i].y);
        }
        static const int offsets[][2] = {{0,0},{1,0},{-1,0},{0,-1},{1,-1},{-1,-1},
                                         {2,0},{-2,0},{0,-2}};
        int tries = piece.color == 1 ? 9 : 6;
        for (int i = 0; i < tries; i++) {
            if (adjust(rotated, x+offsets[i][0], y+shift+offsets[i][1])) {
                turned = true;
                cue(TURN);
                changed = true;
                break;
            }
        }
    } else if (key == ' ') {
        while (fits(&piece, x, y+1)) {
            y++;
            score += 2;
            turned = false;
        }
        lock();
        changed = true;
    } else if (key == CIEL_KEY_DOWN || key == 's') {
        if (!fits(&piece, x, y+1))
            lock();
        else {
            y++;
            score++;
            turned = false;
            timer = grounded = 0;
        }
        changed = true;
    } else {
        int dx = key == CIEL_KEY_LEFT || key == 'a' ? -1 :
                 key == CIEL_KEY_RIGHT || key == 'd' ? 1 : 0;
        if (dx) {
            held_dir = dx;
            repeat = 5;
            if (adjust(piece, x+dx, y)) {
                turned = false;
                changed = true;
            }
        }
    }
    if (changed)
        damage(0, 0, CIEL_GUI_SURFACE_MAX_WIDTH, CIEL_GUI_SURFACE_MAX_HEIGHT);
}

void game_pointer(int u, int w, bool pressed) { (void)u; (void)w; (void)pressed; }

static int interval(void)
{
    static const int ticks[] = {40,35,30,26,22,19,16,13,11,9,8,7,6,5,4,2};
    return ticks[smaller(level, 16)-1];
}

bool game_step(void)
{
    bool changed = false;
    int dir = horizontal();
    if (dir != held_dir) {
        repeat = 1;
        held_dir = dir;
    }
    if (dir && --repeat <= 0) {
        changed = adjust(piece, x+dir, y);
        if (changed)
            turned = false;
        repeat = 2;
    }
    bool soft = lowering();
    if (!fits(&piece, x, y+1)) {
        if (++grounded >= (soft ? SOFT_LOCK_TICKS : LOCK_TICKS)) {
            lock();
            return true;
        }
    } else if (++timer >= (soft ? SOFT_TICKS : interval())) {
        timer = grounded = 0;
        y++;
        turned = false;
        if (soft)
            score++;
        changed = true;
    }
    return changed;
}

static void crystal(ciel_canvas_t *c, int x, int y, int s, unsigned color)
{
    if (x+s <= c->tx || y+s <= c->ty || x >= c->tx+c->width || y >= c->ty+c->height)
        return;
    unsigned base = tint(color), light = ciel_color_midpoint(base, 0xffffff);
    unsigned dark = ciel_color_midpoint(base, 0x101020);
    for (int i = 0; i < s-1; i++) {
        int edge = smaller(i, s-2-i);
        ciel_canvas_fill(c, x, y+i, s-1, 1, i < s/2 ? light : dark);
        ciel_canvas_fill(c, x, y+i, edge, 1, base);
        ciel_canvas_fill(c, x+s-1-edge, y+i, edge, 1, ciel_color_midpoint(dark, base));
    }
    int b = larger(2, s/5);
    ciel_canvas_fill(c, x+b, y+b, s-1-2*b, s-1-2*b, base);
    bevel(c, x+b, y+b, s-1-2*b, s-1-2*b, light, dark);
    ciel_canvas_fill(c, x+1, y, s-3, 1, 0xffffff);
    ciel_canvas_fill(c, x+2, y+1, 1, s/4, 0xffffff);
    ciel_canvas_fill(c, x+1, y+2, s/4, 1, 0xffffff);
}

static void draw(ciel_canvas_t *c, const cluster_t *p, int u, int v, int s, bool ghost)
{
    for (int i = 0; i < BLOCKS; i++) {
        crystal_t a = p->cell[i];
        int px = u+s*a.x, py = v+s*a.y;
        if (ghost)
            ciel_canvas_frame(c, px+2, py+2, s-5, s-5, tint(p->color));
        else
            crystal(c, px, py, s, p->color);
    }
}

static void sidebar(ciel_canvas_t *c, int u, int v, int w, int h)
{
    const ciel_gui_theme_t *t = c->theme;
    ciel_canvas_fill(c, u, v, w, h, t->panel);
    int box = smaller(100, w-20), left = u+(w-box)/2;
    int high = smaller(80, h/3), cell = smaller(22, (high-8)/2);
    ciel_canvas_text(c, left, v+6, box, "Next", t->foreground);
    ciel_canvas_fill(c, left, v+26, box, high, tint(0));
    bevel(c, left, v+26, box, high, t->border, 0xffffff);
    int min_x = 0, max_x = 0, max_y = 0;
    for (int i = 0; i < BLOCKS; i++) {
        min_x = smaller(min_x, next.cell[i].x);
        max_x = larger(max_x, next.cell[i].x);
        max_y = larger(max_y, next.cell[i].y);
    }
    draw(c, &next, left+(box-(max_x+min_x+1)*cell)/2,
         v+26+(high-(max_y+1)*cell)/2, cell, false);
    const char *labels[] = {"Rows", "To level up", "Streak"};
    unsigned values[] = {lines, ROW_TARGET-lines%ROW_TARGET, combo};
    int row = v+high+38;
    for (int i = 0; i < 3; i++, row += 47) {
        char n[11];
        ciel_u32(n, values[i]);
        if (h < 266) {
            ciel_canvas_text(c, left, v+high+33+i*20, box, i == 1 ? "To go" : labels[i], t->foreground);
            ciel_canvas_text(c, left+box-8*strlen(n), v+high+33+i*20, box, n, t->foreground);
        } else {
            ciel_canvas_text(c, left, row, box, labels[i], t->foreground);
            ciel_canvas_fill(c, left, row+18, box, 21, t->surface);
            bevel(c, left, row+18, box, 21, t->border, 0xffffff);
            ciel_canvas_text(c, left+box-6-8*strlen(n), row+21, box, n, t->foreground);
        }
    }
    if (h >= 288) {
        int part = box/ROW_TARGET;
        for (int i = 0; i < ROW_TARGET; i++)
            ciel_canvas_fill(c, left+i*part, row+2, part-2, 8,
                             i < lines%ROW_TARGET ? tint(1) : t->border);
    }
    if (h >= 360) {
        char value[12] = "+";
        ciel_u32(value+1, last_bonus);
        ciel_canvas_text(c, left, row+28, box, "Last bonus", t->foreground);
        ciel_canvas_fill(c, left, row+48, box, 44, tint(0));
        bevel(c, left, row+48, box, 44, t->border, 0xffffff);
        ciel_canvas_text(c, left+6, row+53, box-12, last_bonus ? last_move : "No bonus", 0xffffff);
        ciel_canvas_text(c, left+6, row+71, box-12, value, tint(1));
    }
}

void game_paint(ciel_canvas_t *c, int u, int v, int w, int h)
{
    int s = smaller((w-118)/W, h/H);
    int sw = smaller(126, w-W*s);
    int bx = u+(w-sw-W*s)/2, by = v+(h-H*s)/2;
    ciel_canvas_fill(c, u, v, w, h, c->theme->panel);
    ciel_canvas_fill(c, bx, by, W*s, H*s, tint(0));
    sidebar(c, bx+W*s, by, sw, H*s);
    for (int j = larger(0, (c->ty-by)/s); j < H && by+j*s < c->ty+c->height; j++)
        for (int i = 0; i < W; i++) {
            int px = bx+i*s, py = by+j*s;
            unsigned color = ice[j*W+i];
            if (color)
                crystal(c, px, py, s, color);
            else if (j && i)
                ciel_canvas_fill(c, px-1, py-1, 1, 1, 0x48506a);
        }
    if (state != LOST) {
        int dest = y;
        while (fits(&piece, x, dest+1))
            dest++;
        if (state != PAUSED)
            draw(c, &piece, bx+x*s, by+dest*s, s, true);
        draw(c, &piece, bx+x*s, by+y*s, s, false);
    }
}

ARCADE_MAIN()
