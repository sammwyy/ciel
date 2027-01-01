#include <gameng.h>
#include <string.h>

enum {
    TW = 608, TH = 384, FELT = 0x086845, INK = 0x181b27,
    MINE = 16, FLAG = 32, OPEN = 64
};

typedef struct {
    int w, h, count, flags, opened, hit;
    uint8_t grid[480];
    uint8_t previous[480];
    int origin;
} mines_game_t;

static const gameng_phrase_t sfx_reveal = { 12,  83,  30, 0,  0, {69} };
static const gameng_phrase_t sfx_mark   = { 45,  96,  36, 3,  0, {64, 72} };
static const gameng_phrase_t sfx_blast  = {116, 122, 126, 5, 90, {34, 29} };
static const gameng_phrase_t sfx_win    = {  8, 112, 160, 8,  0, {67, 72, 76, 79, 84} };

static int around(const mines_game_t *m, int index, int out[8])
{
    int n = 0, w = m->w, x = index % w, y = index / w;
    for (int j = gameng_max(0, y - 1); j <= gameng_min(m->h - 1, y + 1); j++)
        for (int i = gameng_max(0, x - 1); i <= gameng_min(w - 1, x + 1); i++)
            if (j * w + i != index)
                out[n++] = j * w + i;
    return n;
}

static void scatter(gameng_t *eng, mines_game_t *m, int safe)
{
    int neighbor[8], remaining = m->count;
    while (remaining) {
        int k = (int)gameng_rand_below(eng, (unsigned)(m->w * m->h));
        if ((m->grid[k] & MINE) ||
            (gameng_abs(k % m->w - safe % m->w) <= 1 &&
             gameng_abs(k / m->w - safe / m->w) <= 1))
            continue;
        m->grid[k] |= MINE;
        int n = around(m, k, neighbor);
        for (int i = 0; i < n; i++)
            m->grid[neighbor[i]]++;
        remaining--;
    }
}

static void uncover(gameng_t *eng, mines_game_t *m, int k)
{
    uint8_t *a = m->grid;
    if ((a[k] & FLAG) || eng->result)
        return;
    if (a[k] & MINE) {
        m->hit = k;
        gameng_set_result(eng, "Mine hit!  F2 for a new field");
        return;
    }
    uint16_t queue[480];
    int n = 1;
    a[k] |= OPEN;
    queue[0] = (uint16_t)k;
    for (int i = 0; i < n; i++) {
        if (a[queue[i]] & 15)
            continue;
        int near[8], count = around(m, queue[i], near);
        for (int j = 0; j < count; j++)
            if (!(a[near[j]] & (FLAG | OPEN))) {
                a[near[j]] |= OPEN;
                queue[n++] = (uint16_t)near[j];
            }
    }
    m->opened += n;
    if (m->opened + m->count == m->w * m->h)
        gameng_set_result(eng, "Field cleared!  F2 for a new field");
}

static void mines_dig(gameng_t *eng, mines_game_t *m, int k, bool right)
{
    uint8_t *a = m->grid;
    if (right) {
        if (!(a[k] & OPEN)) {
            a[k] ^= FLAG;
            m->flags += (a[k] & FLAG) ? 1 : -1;
        }
    } else if (a[k] & OPEN) {
        int nearby[8], count = around(m, k, nearby), flags = 0;
        for (int i = 0; i < count; i++)
            flags += !!(a[nearby[i]] & FLAG);
        if (flags == (a[k] & 15))
            for (int i = 0; i < count; i++)
                if (!(a[nearby[i]] & OPEN))
                    uncover(eng, m, nearby[i]);
    } else if (!(a[k] & FLAG)) {
        if (!m->opened)
            scatter(eng, m, k);
        uncover(eng, m, k);
    }
}

static int square_size(int option) { return option == 0 ? 32 : option == 1 ? 21 : 19; }

static void mine_square(gameng_gfx_t *g, int x, int y, int size, int cell, bool hit, bool show)
{
    static const uint32_t colors[] = {
        0, 0x123cbb, 0x087438, 0xb82621, 0x282472, 0x882619, 0x096b79, 0x181818, 0x51515a
    };
    int u = x + size / 2, v = y + size / 2;
    gameng_fill(g, x, y, size, size, hit ? 0xf36048 : 0xc4c9cf);
    if (cell & OPEN) {
        gameng_frame(g, x, y, size, size, 0xa6acb5);
        if (cell & 15)
            gameng_number(g, u - 4, v - 8, cell & 15, colors[cell & 15]);
    } else if ((show || hit) && (cell & MINE)) {
        for (int i = -6; i <= 6; i++) {
            gameng_pixel(g, u + i, v + i, INK);
            gameng_pixel(g, u - i, v + i, INK);
        }
        gameng_fill(g, u - 7, v, 15, 1, INK);
        gameng_fill(g, u, v - 7, 1, 15, INK);
        gameng_disc(g, u, v, 5, INK);
        gameng_disc(g, u - 2, v - 2, 1, 0xffffff);
    } else {
        gameng_bevel(g, x, y, size, size, 0xffffff, 0x525961);
        gameng_bevel(g, x + 1, y + 1, size - 2, size - 2, 0xeef3fa, 0x888c94);
        if (cell & FLAG) {
            gameng_fill(g, u + 2, v - 7, 2, 13, INK);
            gameng_fill(g, u - 4, v + 5, 11, 2, INK);
            for (int i = 0; i < 7; i++)
                gameng_fill(g, u - 6 + gameng_abs(i - 3) * 2, v - 7 + i,
                            8 - gameng_abs(i - 3) * 2, 1, 0xdb1120);
            if (show)
                gameng_text(g, u - 4, v - 7, "X", INK);
        }
    }
}

static void mines_init(gameng_t *eng, void *user, int option)
{
    (void)eng;
    mines_game_t *m = (mines_game_t *)user;
    memset(m, 0, sizeof(*m));
    m->w = option == 0 ? 9 : option == 1 ? 16 : 30;
    m->h = option ? 16 : 9;
    m->count = option == 0 ? 10 : option == 1 ? 40 : 99;
    m->hit = -1;
}

static void mines_click(gameng_t *eng, void *user, int x, int y, unsigned buttons)
{
    mines_game_t *m = (mines_game_t *)user;
    int s = square_size(eng->option), w = m->w * s, h = m->h * s;
    x -= (TW - w) / 2;
    y -= (TH + 36 - h) / 2;
    if (eng->result || !gameng_inside(x, y, 0, 0, w, h))
        return;
    int k = y / s * m->w + x / s;
    memcpy(m->previous, m->grid, sizeof(m->previous));
    int opened = m->opened, flags = m->flags;
    mines_dig(eng, m, k, (buttons & GAMENG_MOUSE_RIGHT) != 0);
    m->origin = k;
    if (m->hit >= 0) {
        gameng_sfx_phrase(eng, &sfx_blast);
        gameng_animate(eng, 7);
    } else if (m->opened > opened) {
        gameng_sfx_phrase(eng, eng->result ? &sfx_win : &sfx_reveal);
        gameng_animate(eng, m->opened > opened + 1 ? 7 : 0);
    } else if (m->flags != flags) {
        gameng_sfx_phrase(eng, &sfx_mark);
    }
}

static void mines_draw(gameng_t *eng, gameng_gfx_t *g, void *user)
{
    mines_game_t *m = (mines_game_t *)user;
    int s = square_size(eng->option), w = m->w * s, h = m->h * s;
    int x = (TW - w) / 2, y = (TH + 36 - h) / 2;
    gameng_fill(g, x - 6, y - 36, w + 12, h + 42, 0xc4c9cf);
    gameng_bevel(g, x - 6, y - 36, w + 12, h + 42, 0xffffff, 0x50535a);
    gameng_text(g, x + 4, y - 26, "Mines", INK);
    gameng_text(g, x + w - 118, y - 26, "Cleared", INK);
    gameng_number(g, x + 58, y - 26, m->count - m->flags, 0x921619);
    gameng_number(g, x + w - 48, y - 26, m->opened, INK);
    bool show = eng->result != NULL;
    int anim = gameng_anim_frames(eng);
    for (int j = 0; j < m->h; j++)
        for (int i = 0; i < m->w; i++) {
            int k = j * m->w + i;
            if (!gameng_visible(g, x + i * s, y + j * s, s, s))
                continue;
            int cell = m->grid[k];
            if (anim && m->hit < 0 && !(m->previous[k] & OPEN)) {
                int d = gameng_max(gameng_abs(m->origin % m->w - i),
                                   gameng_abs(m->origin / m->w - j));
                if (d > gameng_anim_slide(eng, 0, m->w))
                    cell = m->previous[k];
            }
            mine_square(g, x + i * s, y + j * s, s, cell, k == m->hit, show);
            if (k == m->hit && anim)
                gameng_disc(g, x + i * s + s / 2, y + j * s + s / 2,
                            anim * s / 15, anim > 3 ? 0xffd13b : 0xff5e0a);
        }
}

static const gameng_config_t mines_config = {
    .title = "Minefield",
    .tip = "Left: uncover   Right: flag   Number: open neighbors",
    .rules = {
        "Clear every safe square. The first click is safe.",
        "Numbers count the mines touching that square.",
        "Right-click a suspected mine to flag or unflag it."
    },
    .options = { "Small - 10 mines", "Medium - 40 mines", "Large - 99 mines" },
    .width = TW,
    .height = TH,
    .background = FELT,
    .vsync = true,
    .on_init = mines_init,
    .on_draw = mines_draw,
    .on_click = mines_click,
};

#ifndef GAMENG_TEST_NO_MAIN
int main(void)
{
    static mines_game_t state;
    return gameng_run(&mines_config, &state);
}
#endif
