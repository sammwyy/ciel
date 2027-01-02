#include "arcade.h"
#include <ciel/string.h>

const game_t game = {
    "Snake", "The Orchard", "Arrows or WASD to turn.",
    "Eat apples. Avoid the fence.", 456, 312, false, NULL, false
};

enum { COLS = 24, ROWS = 16, CELLS = COLS*ROWS };
static uint16_t body[CELLS];
static int length, dir, turns[2], queued, apple, delay;
static int board_x, board_y, cell_s;
static const int dx[] = {1, 0, -1, 0}, dy[] = {0, 1, 0, -1};

static void dirty_cell(int pos)
{
    if (cell_s <= 0)
        return;
    damage(board_x + (pos % COLS) * cell_s - 2,
           board_y + (pos / COLS) * cell_s - 2,
           cell_s + 4, cell_s + 4);
}

static bool occupied(int pos, int count)
{
    for (int i = 0; i < count; i++)
        if (body[i] == pos)
            return true;
    return false;
}

static void place(void)
{
    int skip = roll(CELLS-length);
    for (int i = 0; i < CELLS; i++)
        if (!occupied(i, length) && !skip--) {
            apple = i;
            return;
        }
}

void game_reset(void)
{
    length = 9;
    dir = queued = 0;
    delay = 10;
    for (int i = 0; i < length; i++)
        body[i] = i <= 4 ? 7*COLS+10-i : i <= 6 ? (i+3)*COLS+6 : 9*COLS+i;
    apple = 7*COLS+17;
    strcpy(status, "Speed 1");
}

void game_key(unsigned key)
{
    int next;
    switch (key) {
    case 'd': case CIEL_KEY_RIGHT: next = 0; break;
    case 's': case CIEL_KEY_DOWN: next = 1; break;
    case 'a': case CIEL_KEY_LEFT: next = 2; break;
    case 'w': case CIEL_KEY_UP: next = 3; break;
    default: return;
    }
    int last = queued ? turns[queued-1] : dir;
    if (queued < 2 && (next&1) != (last&1))
        turns[queued++] = next;
}

void game_pointer(int x, int w, bool pressed) { (void)x; (void)w; (void)pressed; }

bool game_step(void)
{
    if (--delay > 0)
        return false;
    if (queued) {
        dir = turns[0];
        turns[0] = turns[1];
        queued--;
    }
    int x = body[0]%COLS+dx[dir], y = body[0]/COLS+dy[dir], pos = y*COLS+x;
    bool grow = pos == apple;
    if (x < 0 || x >= COLS || y < 0 || y >= ROWS || occupied(pos, length-!grow)) {
        state = LOST;
        return true;
    }
    int old_head = body[0];
    int old_tail = body[length - 1];
    int old_prev_tail = length > 1 ? body[length - 2] : old_tail;
    int old_apple = apple;
    if (grow)
        length++;
    memmove(body+1, body, (length-1)*sizeof(*body));
    body[0] = pos;
    if (grow) {
        score += 10*level;
        level = smaller(6, 1+(length-9)/4);
        ciel_u32(status+6, level);
        sound(12, 76+(length%5)*2, 120);
        sound(45, 64, 80);
        if (length == CELLS)
            state = WON;
        else
            place();
    }
    delay = 9-level;
    if (cell_s <= 0 || state == WON)
        return true;
    if (!grow) {
        dirty_cell(old_tail);
        dirty_cell(old_prev_tail);
    } else {
        dirty_cell(old_apple);
        dirty_cell(apple);
    }
    dirty_cell(old_head);
    dirty_cell(body[0]);
    return false;
}

static const unsigned palette[] = {
    0x15271a, 0x095b28, 0x32922b, 0x70ca2e, 0xbcec45, 0xffffba,
    0xffffff, 0x810e0a, 0xe22712, 0xff7844
};
static const char head[] =
    "...0000000......"
    "..014444440....."
    ".01445555640...."
    "01444000054400.."
    "023406660043340."
    "033306600042230."
    "0233400004330130"
    "0123333333322130"
    "0122333332221100"
    "0112222221110077"
    ".0111100000050.8"
    "..05555555550..."
    "...000000000...."
    "................"
    "................"
    "................";
static const char scale[] =
    "....00000000...."
    "..001444444100.."
    ".01445555554410."
    ".04444444444440."
    "0144433223344410"
    "0244332112334430"
    "0233321111233330"
    "0233321111233330"
    "0233322112233320"
    "0123332222333220"
    "0122233333322210"
    ".01122222222110."
    ".05511111111550."
    "..005555555500.."
    "....00000000...."
    "................";
static const char fruit[] =
    ".........0.000.."
    "........0.04310."
    "........001110.."
    "....777.0777...."
    "..779987798877.."
    ".78999998888887."
    ".79669888888887."
    "7896688888888870"
    "7899888888888870"
    "7888888888888770"
    ".78888888888770."
    ".78888888887770."
    "..788888877770.."
    "...7778877770..."
    "....00770700...."
    "................";

static void fence(ciel_canvas_t *c, int x, int y, int w, int h)
{
    ciel_canvas_fill(c, x, y, w, h, 0x78482a);
    for (int j = 0; j < 2; j++) {
        int py = y+j*(h-11), px = x+j*(w-11);
        for (int i = 0; i < w; i += 24) {
            int len = smaller(w-i, 24);
            ciel_canvas_fill(c, x+i, py, len, 10, 0xb9763e);
            bevel(c, x+i, py, len, 10, 0xffcf79, 0x583820);
            ciel_canvas_fill(c, x+i+2, py+2, len-6, 1, 0xe6a85c);
            if (len > 8)
                ciel_canvas_fill(c, x+i+4, py+5, 2, 2, 0x563825);
        }
        for (int i = 0; i < h; i += 24) {
            int len = smaller(h-i, 24);
            ciel_canvas_fill(c, px, y+i, 11, len, 0xb9763e);
            bevel(c, px, y+i, 11, len, 0xffcf79, 0x583820);
            ciel_canvas_fill(c, px+2, y+i+2, 1, len-5, 0xe6a85c);
            if (len > 8)
                ciel_canvas_fill(c, px+5, y+i+4, 2, 2, 0x563825);
        }
    }
}

void game_paint(ciel_canvas_t *c, int x, int y, int w, int h)
{
    int s = smaller((w-24)/COLS, (h-24)/ROWS);
    ciel_canvas_fill(c, x, y, w, h, 0x355d29);
    x += (w-s*COLS)/2;
    y += (h-s*ROWS)/2;
    board_x = x;
    board_y = y;
    cell_s = s;
    fence(c, x-11, y-11, COLS*s+22, ROWS*s+22);
    ciel_canvas_fill(c, x, y, COLS*s, ROWS*s, 0xb3cf71);
    bevel(c, x, y, COLS*s, ROWS*s, 0x789943, 0xd2e694);
    for (int j = larger(0, (c->ty-y)/s); j < ROWS && y+j*s < c->ty+c->height; j++)
        for (int i = larger(0, (c->tx-x)/s); i < COLS && x+i*s < c->tx+c->width; i++) {
            int u = x+i*s+s/2, v = y+j*s+s/2;
            unsigned r = (i*1759+j*8123+i*j*3059)%101;
            if (r < 18) {
                ciel_canvas_fill(c, u-2, v-2, 1, 3, 0x8daf4d);
                ciel_canvas_fill(c, u, v, 1, 2, 0x86a940);
                ciel_canvas_fill(c, u+2, v-3, 1, 3, 0xd8e694);
            } else if (r == 45 || r == 28) {
                ciel_canvas_fill(c, u-1, v-3, 2, 6, 0xffffe0);
                ciel_canvas_fill(c, u-3, v-1, 6, 2, 0xffffe0);
                ciel_canvas_fill(c, u-1, v-1, 2, 2, 0xe7a31d);
            }
        }
    for (int i = length-1; i >= 0; i--) {
        int u = x+body[i]%COLS*s, v = y+body[i]/COLS*s;
        if (i) {
            int a = x+body[i-1]%COLS*s, b = y+body[i-1]/COLS*s;
            ciel_canvas_fill(c, (a+u)/2+2, (b+v)/2+2, s-4, s-4, 0x17551b);
        }
        sprite(c, u, v, s, i ? scale : head, 16, palette, i ? 0 : dir);
    }
    if (state != WON)
        sprite(c, x+apple%COLS*s, y+apple/COLS*s, s, fruit, 16, palette, 0);
}

ARCADE_MAIN()
