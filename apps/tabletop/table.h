#ifndef TABLE_H
#define TABLE_H

#include <ciel/widgets.h>
#include <ciel/string.h>

enum { MINES, BOXES, TILES, KLONDIKE, SPIDER, FREECELL, CHESS };
enum { TW = 608, TH = 384, FELT = 0x086845, LINEN = 0xfff8da, INK = 0x181b27 };
typedef ciel_canvas_t canvas_t;

typedef struct {
    const char *name, *tip, *rules[3], *options[3];
    int kind;
    void (*init)(void);
    void (*draw)(canvas_t *c);
    void (*click)(int x, int y, bool right);
    void (*key)(unsigned key);
} board_t;

extern const board_t board;

typedef struct {
    int w, h, count, flags, opened, hit;
    uint8_t grid[480];
} mines_t;

typedef struct {
    char map[12*10];
    int player, pushes;
} boxes_t;

typedef struct {
    uint8_t tile[144];
    int remaining;
} tiles_t;

typedef struct {
    uint8_t deck[104], stock, waste[24], discarded, foundation[4], cells[4], runs;
    /* Tableau piles occupy consecutive ranges in the same array. */
    uint8_t cards[104], count[10], hidden[10];
} cards_t;

typedef struct {
    int8_t square[64];
    int side, rights, ep, quiet, from, to;
    bool check;
} chess_t;

typedef struct {
    unsigned moves;
    const char *result;
    union {
        mines_t mines;
        boxes_t boxes;
        tiles_t tiles;
        cards_t cards;
        chess_t chess;
    };
} position_t;

extern position_t pos;
extern int mode, option, selected, offset;
extern const char *message;
enum effect {
    SILENCE, PICK_UP, PUT_DOWN, DRAW, FAN, FOUNDATION, SHUFFLE, PAIR, HINT,
    STEP, SHOVE, DOCK, REVEAL, MARK, BLAST, CHESS_MOVE, CAPTURE, CHECK, BACK, WIN
};
void feedback(enum effect effect, int frames);
void play_effect(enum effect effect);
bool stream_effects(void);
void quiet(void);
extern int frames_left;
int slide(int from, int to);
void remember(void);
unsigned random_below(unsigned n);
void shuffle(uint8_t *a, int n);
void start(int variant);
void cards_init(void);
void cards_click(int x, int y, bool right);
void cards_draw(canvas_t *c);
void relief(canvas_t *c, int x, int y, int w, int h, unsigned light, unsigned dark);
void label(canvas_t *c, int x, int y, const char *text, unsigned color);
void number(canvas_t *c, int x, int y, int n, unsigned color);
void dot(canvas_t *c, int x, int y, int radius, unsigned color);

static inline bool inside(int x, int y, int u, int v, int w, int h)
{
    return x >= u && x < u+w && y >= v && y < v+h;
}
static inline bool visible(canvas_t *c, int x, int y, int w, int h)
{
    return x+w > c->tx && y+h > c->ty && x < c->tx+c->width && y < c->ty+c->height;
}
static inline int min(int a, int b) { return a < b ? a : b; }
static inline int max(int a, int b) { return a > b ? a : b; }
static inline int magnitude(int a) { return a < 0 ? -a : a; }

#endif
