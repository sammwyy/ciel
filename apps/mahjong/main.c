#include <gameng.h>
#include <string.h>

enum { TW = 608, TH = 384, FELT = 0x086845, LINEN = 0xfff8da, INK = 0x181b27, HISTORY = 32 };

typedef struct {
    uint8_t tile[144];
    int remaining;
} mahjong_state_t;

typedef struct {
    mahjong_state_t state;
    mahjong_state_t history[HISTORY];
    int selected;
    int hint_mate;
    int removed[2];
    int matching_face;
} mahjong_game_t;

static const gameng_phrase_t sfx_pick    = { 45,  67,  28, 0,  0, {74} };
static const gameng_phrase_t sfx_pair    = {  8, 104, 100, 5,  0, {76, 81} };
static const gameng_phrase_t sfx_hint    = {  4,  86,  90, 6,  0, {67, 72} };
static const gameng_phrase_t sfx_shuffle = { 12,  65,  32, 3, 34, {65, 60, 62, 57} };
static const gameng_phrase_t sfx_back    = { 45,  73,  36, 4,  0, {67, 60} };
static const gameng_phrase_t sfx_win     = {  8, 112, 160, 8,  0, {67, 72, 76, 79, 84} };

/* Three aligned terraces. Only the exposed left/right ends can be lifted. */
static int tile_x(int i) { return i < 96 ? i % 12 : i < 136 ? 2 + (i - 96) % 8 : 4 + (i - 136) % 4; }
static int tile_y(int i) { return i < 96 ? i / 12 : i < 136 ? 1 + (i - 96) / 8 : 3 + (i - 136) / 4; }
static int layer(int i) { return (i >= 96) + (i >= 136); }
static int left_edge(int i) { return 76 + tile_x(i) * 38 - layer(i) * 5; }
static int top_edge(int i) { return 24 + tile_y(i) * 42 - layer(i) * 6; }

static bool mahjong_free_tile(const mahjong_game_t *m, int i)
{
    if (!m->state.tile[i])
        return false;
    int x = tile_x(i), y = tile_y(i), z = layer(i);
    if (z == 0 && x >= 2 && x < 10 && y >= 1 && y < 6 && m->state.tile[96 + (y - 1) * 8 + x - 2])
        return false;
    if (z < 2 && x >= 4 && x < 8 && y >= 3 && y < 5 && m->state.tile[136 + (y - 3) * 4 + x - 4])
        return false;
    return x == z * 2 || x == 11 - z * 2 || !m->state.tile[i - 1] || !m->state.tile[i + 1];
}

static bool mahjong_hint(mahjong_game_t *m, bool select)
{
    int seen[37] = {0};
    for (int i = 0; i < 144; i++)
        if (mahjong_free_tile(m, i)) {
            int face = m->state.tile[i];
            if (seen[face]) {
                if (select) {
                    m->selected = seen[face] - 1;
                    m->hint_mate = i;
                }
                return true;
            }
            seen[face] = i + 1;
        }
    return false;
}

static void mahjong_init(gameng_t *eng, void *user, int option)
{
    (void)option;
    mahjong_game_t *m = (mahjong_game_t *)user;
    memset(&m->state, 0, sizeof(m->state));
    m->selected = -1;
    m->hint_mate = -1;
    m->matching_face = 0;

    uint8_t pairs[72];
    for (int i = 0; i < 72; i++)
        pairs[i] = (uint8_t)(1 + i / 2);
    gameng_shuffle(eng, pairs, 72);
    int k = 0;
    for (int z = 2; z >= 0; z--) {
        int w = 12 - 4 * z, h = z == 2 ? 2 : z == 1 ? 5 : 8;
        int base = z == 2 ? 136 : z == 1 ? 96 : 0;
        uint8_t order[96], left[8], right[8];
        for (int row = 0; row < h; row++) {
            left[row] = (uint8_t)(base + row * w);
            right[row] = (uint8_t)(left[row] + w - 1);
            memset(order + row * w, row, (size_t)w);
        }
        gameng_shuffle(eng, order, w * h);
        for (int i = 0; i < w * h; i++) {
            int row = order[i];
            int index = gameng_rand_below(eng, 2) ? left[row]++ : right[row]--;
            m->state.tile[index] = pairs[k++ / 2];
        }
    }
    m->state.remaining = 144;
    gameng_undo_attach(eng, &m->state, sizeof(m->state), m->history, HISTORY);
}

static void mahjong_remix(gameng_t *eng, mahjong_game_t *m)
{
    uint8_t a[144], where[144];
    int n = 0, first = -1, second = -1;
    for (int i = 0; i < 144; i++)
        if (m->state.tile[i]) {
            if (mahjong_free_tile(m, i)) {
                second = first;
                first = n;
            }
            where[n] = (uint8_t)i;
            a[n++] = m->state.tile[i];
        }
    gameng_undo_push(eng);
    gameng_shuffle(eng, a, n);
    if (second < 0) {
        memset(m->state.tile, 0, sizeof(m->state.tile));
        for (int i = 0; i < n; i++)
            where[i] = (uint8_t)i;
        first = 0;
        second = gameng_min(11, n - 1);
    }
    for (int i = 0; i < n; i++)
        if (i != first && a[i] == a[first]) {
            a[i] = a[second];
            a[second] = a[first];
            break;
        }
    for (int i = 0; i < n; i++)
        m->state.tile[where[i]] = a[i];
    m->selected = -1;
    m->hint_mate = -1;
    m->matching_face = 0;
    gameng_sfx_phrase(eng, &sfx_shuffle);
    gameng_animate(eng, 5);
}

static void mahjong_pick(gameng_t *eng, mahjong_game_t *m, int i)
{
    m->hint_mate = -1;
    if (!mahjong_free_tile(m, i)) {
        gameng_set_status(eng, "Blocked. Choose a tile with an open side and no tile above.");
        return;
    }
    gameng_set_status(eng, NULL);
    if (m->selected == i) {
        m->selected = -1;
    } else if (m->selected >= 0 && m->state.tile[m->selected] == m->state.tile[i]) {
        int old = m->selected;
        m->removed[0] = old;
        m->removed[1] = i;
        m->matching_face = m->state.tile[i];
        gameng_undo_push(eng);
        m->state.tile[i] = m->state.tile[old] = 0;
        m->state.remaining -= 2;
        m->selected = -1;
        if (!m->state.remaining)
            gameng_set_result(eng, "All pairs cleared!  F2 for a new board");
        else if (!mahjong_hint(m, false))
            gameng_set_status(eng, "No open pair. Press S to shuffle.");
        gameng_sfx_phrase(eng, eng->result ? &sfx_win : &sfx_pair);
        gameng_animate(eng, 7);
    } else {
        m->selected = i;
        gameng_sfx_phrase(eng, &sfx_pick);
    }
}

static void mahjong_undo(gameng_t *eng, void *user)
{
    mahjong_game_t *m = (mahjong_game_t *)user;
    m->selected = -1;
    m->hint_mate = -1;
    gameng_sfx_phrase(eng, &sfx_back);
}

static void draw_tile(gameng_gfx_t *g, int x, int y, int face, bool marked)
{
    if (!gameng_visible(g, x, y, 39, 46))
        return;
    gameng_fill(g, x + 1, y + 1, 38, 45, 0x043a2e);
    gameng_fill(g, x, y + 4, 37, 40, 0xc79d54);
    gameng_fill(g, x, y, 37, 40, marked ? 0xffdf75 : 0xfff6d6);
    gameng_bevel(g, x, y, 37, 40, 0xffffff, 0x796838);
    if (marked)
        gameng_frame(g, x + 1, y + 1, 35, 38, 0xb54512);
    int group = (face - 1) / 9, rank = (face - 1) % 9 + 1;
    uint32_t ink = group == 0 ? 0x184491 : group == 1 ? 0x007443 : 0xb22624;
    if (group == 3) {
        static const char *const symbols[] = {"E","S","W","N","R","G","B","Sun","Ice"};
        const char *s = symbols[rank - 1];
        ink = rank <= 4 ? INK : rank == 6 ? 0x008542 : rank == 7 ? 0x214494 : 0xad2921;
        gameng_frame(g, x + 4, y + 5, 29, 30, ink);
        int tw = (int)gameng_text_width(g, s);
        gameng_text(g, x + (37 - tw) / 2, y + 12, s, ink);
    } else {
        gameng_number(g, x + 3, y + 1, rank, ink);
        for (int j = 0; j < rank; j++) {
            int u = x + 14 + (j % 3) * 8, v = y + 12 + (j / 3) * 10;
            if (group == 0) {
                gameng_disc(g, u, v, 3, ink);
                gameng_disc(g, u, v, 1, 0xffeaa0);
            } else if (group == 1) {
                gameng_fill(g, u - 2, v - 4, 4, 8, ink);
                gameng_fill(g, u - 2, v, 4, 1, 0x83d882);
            } else {
                for (int d = -3; d <= 3; d++)
                    gameng_fill(g, u - 3 + gameng_abs(d), v + d, 7 - 2 * gameng_abs(d), 1, ink);
            }
        }
    }
}

static void mahjong_key(gameng_t *eng, void *user, unsigned k, unsigned mods)
{
    (void)mods;
    mahjong_game_t *m = (mahjong_game_t *)user;
    if (k == CIEL_KEY_ESCAPE) {
        m->selected = -1;
        m->hint_mate = -1;
        gameng_set_status(eng, NULL);
        return;
    }
    if (eng->result)
        return;
    if (k == 's')
        mahjong_remix(eng, m);
    if (k == 'h') {
        gameng_set_status(eng, mahjong_hint(m, true)
                                   ? "Matching pair highlighted"
                                   : "No open pair. Press S to shuffle.");
        gameng_sfx_phrase(eng, &sfx_hint);
    }
}

static void mahjong_click(gameng_t *eng, void *user, int x, int y, unsigned buttons)
{
    (void)buttons;
    mahjong_game_t *m = (mahjong_game_t *)user;
    for (int i = 143; i >= 0; i--)
        if (m->state.tile[i] && gameng_inside(x, y, left_edge(i), top_edge(i), 37, 42)) {
            mahjong_pick(eng, m, i);
            return;
        }
    m->selected = m->hint_mate = -1;
}

static void mahjong_draw(gameng_t *eng, gameng_gfx_t *g, void *user)
{
    mahjong_game_t *m = (mahjong_game_t *)user;
    int anim = gameng_anim_frames(eng);
    for (int i = 0; i < 144; i++)
        if (m->state.tile[i]) {
            int shift = anim && !m->matching_face
                            ? gameng_anim_slide(eng, (tile_y(i) & 1) ? 26 : -26, 0)
                            : 0;
            draw_tile(g, left_edge(i) + shift, top_edge(i), m->state.tile[i],
                      m->selected == i || (m->selected >= 0 && m->hint_mate == i));
        }
    if (anim && m->matching_face)
        for (int k = 0; k < 2; k++) {
            int i = m->removed[k];
            int x = gameng_anim_slide(eng, left_edge(i), TW / 2 - 38 + k * 38);
            int y = gameng_anim_slide(eng, top_edge(i), TH / 2 - 24);
            draw_tile(g, x, y, m->matching_face, true);
        }
    gameng_text(g, 237, 368, "Pairs left:", LINEN);
    gameng_number(g, 336, 368, m->state.remaining / 2, LINEN);
}

static const gameng_config_t mahjong_config = {
    .title = "Mahjong",
    .tip = "Match free tiles. H: hint   S: shuffle   U: undo",
    .rules = {
        "Find pairs with matching faces. A free tile has",
        "nothing on top and an open left or right edge.",
        "H shows a match. S shuffles the remaining tiles."
    },
    .width = TW,
    .height = TH,
    .background = FELT,
    .vsync = true,
    .enable_undo = true,
    .on_init = mahjong_init,
    .on_draw = mahjong_draw,
    .on_click = mahjong_click,
    .on_key = mahjong_key,
    .on_undo = mahjong_undo,
};

#ifndef GAMENG_TEST_NO_MAIN
int main(void)
{
    static mahjong_game_t state;
    return gameng_run(&mahjong_config, &state);
}
#endif
