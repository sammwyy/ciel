#include "arcade.h"
#include <ciel/string.h>

static void begin(int choice);
static void save(void);
static campaign_t campaign = {NULL, begin, save};
const game_t game = {
    "Brickwave", "Dance of the Sugar Plum Fairy",
    "Mouse or arrows. Space to serve.",
    "Catch W: wide, S: slow, +: life, B: bar.", 504, 336, true, &campaign, true
};

enum { W = 504, H = 336, COLS = 12, ROWS = 7, PAD = 304, R = 5, STAGES = 8, RETRIES = 2 };
enum { WIDE = 1, SLOW, LIFE, BARRIER };
typedef struct { int kind, x, y; } drop_t;
typedef struct {
    unsigned version, stage, points, entry, difficulty, lives, retries;
    uint8_t field[ROWS][COLS];
} checkpoint_t;
static checkpoint_t saved;
static char path[CIEL_PATH_MAX], resume[40];
static const char *modes[] = {"Easy", "Normal", "Hard"};
static uint8_t bricks[ROWS][COLS];
static int remaining, lives, chain, paddle, width, x, y, vx, vy, speed;
static int left, top, sw, sh;
static int difficulty, retries, wide, slow, until_drop, fx, fy;
static unsigned entry;
static bool serve, barrier, save_error;
static drop_t drops[3];

static void hud(void)
{
    strcpy(status, "Stage 1/8   Lives 3   Continues 2");
    status[6] += level-1;
    status[18] += lives-3;
    status[32] += retries-RETRIES;
}

static int normal_width(void) { return 120-10*difficulty-2*(level-1); }

static void ready(void)
{
    memset(drops, 0, sizeof(drops));
    wide = slow = fx = fy = chain = 0;
    barrier = false;
    until_drop = 1;
    width = normal_width();
    paddle = W/2;
    speed = 0;
    x = paddle;
    y = PAD-R-2;
    vx = 3;
    vy = -4;
    serve = true;
    hud();
}

static void rack(void)
{
    /* Each row is a twelve-bit mask, left to right. */
    static const uint16_t stages[STAGES][ROWS] = {
        {0xf0f,0xfff,0x7fe,0x3fc,0x1f8,0x0f0,0x060},
        {0x666,0xfff,0x999,0x999,0xfff,0x666,0x000},
        {0x060,0x0f0,0x1f8,0x3fc,0x7fe,0xe67,0xc03},
        {0xe07,0x70e,0x39c,0x1f8,0x39c,0x70e,0xe07},
        {0xfff,0x801,0xbfd,0xa05,0xafd,0xa00,0xfff},
        {0x492,0xdb6,0xfff,0x492,0x492,0xfff,0x924},
        {0x0f0,0x39c,0x606,0xc03,0x666,0x3fc,0x0f0},
        {0xfff,0xfff,0xfff,0xfff,0xfff,0xfff,0xfff}
    };
    remaining = 0;
    for (int j = 0; j < ROWS; j++)
        for (int i = 0; i < COLS; i++) {
            bool solid = stages[level-1][j] & (0x800 >> i);
            bricks[j][i] = solid ? 1+(j+5*level+1)%6 : 0;
            remaining += solid;
        }
    ready();
}

static bool valid(const checkpoint_t *p)
{
    if (p->version != 1 || !p->stage || p->stage > STAGES || p->difficulty > 2 ||
        !p->lives || p->lives > 9 || p->retries > RETRIES || p->points < p->entry)
        return false;
    bool any = false;
    for (int j = 0; j < ROWS; j++)
        for (int i = 0; i < COLS; i++) {
            if (p->field[j][i] > 6)
                return false;
            any |= p->field[j][i] != 0;
        }
    return any;
}

/* A checkpoint always resumes at serve, never mid-flight. Keep the stage
 * entry score separate so spending a continue cannot farm the same bricks. */
static void save(void)
{
    if (state == LOST || state == WON)
        saved = (checkpoint_t){0};
    else {
        saved = (checkpoint_t){1, level, score, entry, difficulty, lives, retries, {{0}}};
        memcpy(saved.field, bricks, sizeof(bricks));
    }
    int fd = *path ? ciel_open(path) : CIEL_ERR_INVALID;
    save_error = (fd < 0 && fd != CIEL_ERR_NOT_FOUND) ||
        ciel_replace_file(path, fd < 0 ? -1 : fd, &saved, sizeof(saved)) != 0;
    if (fd >= 0)
        ciel_close(fd);
}

static void begin(int choice)
{
    campaign.resume = NULL;
    if (!choice && valid(&saved)) {
        level = saved.stage;
        score = saved.points;
        entry = saved.entry;
        difficulty = saved.difficulty;
        lives = saved.lives;
        retries = saved.retries;
        memcpy(bricks, saved.field, sizeof(bricks));
        remaining = 0;
        for (int j = 0; j < ROWS; j++)
            for (int i = 0; i < COLS; i++)
                remaining += !!bricks[j][i];
        ready();
        return;
    }
    level = 1;
    score = entry = 0;
    difficulty = bound(choice-1, 0, 2);
    retries = RETRIES;
    lives = 3;
    rack();
    save();
}

void game_reset(void)
{
    difficulty = 1;
    lives = 3;
    retries = RETRIES;
    rack();
    campaign.resume = NULL;
    if (ciel_path(CIEL_APP_DATA, "campaign", path, sizeof(path))) {
        path[0] = 0;
        return;
    }
    int fd = ciel_open(path);
    if (fd < 0)
        return;
    if (ciel_read(fd, &saved, sizeof(saved)) == sizeof(saved) && valid(&saved)) {
        strcpy(resume, "Resume stage 1 - ");
        resume[13] += saved.stage-1;
        strcat(resume, modes[saved.difficulty]);
        campaign.resume = resume;
    }
    ciel_close(fd);
}

static void dirty(int u, int v, int w, int h)
{
    damage(left+u*sw/W-2, top+v*sh/H-2, w*sw/W+5, h*sh/H+5);
}

static void move(int pos)
{
    int next = bound(pos, width/2, W-width/2);
    if (paddle == next)
        return;
    dirty(paddle-width/2, PAD-15, width, 30);
    paddle = next;
    if (serve)
        x = paddle;
    dirty(paddle-width/2, PAD-15, width, 30);
}

static void resize_paddle(int size)
{
    width = size;
    move(paddle);
    dirty(0, PAD, W, 15);
}

static void bonuses(void)
{
    if (wide && !--wide)
        resize_paddle(normal_width());
    if (slow && !--slow)
        dirty(0, 0, W, 21);
    for (int i = 0; i < 3; i++) {
        drop_t *d = drops+i;
        if (!d->kind)
            continue;
        dirty(d->x-13, d->y-9, 26, 23);
        d->y += 3;
        if (d->y+7 >= PAD && d->y-7 <= PAD+12 &&
            d->x+12 >= paddle-width/2 && d->x-12 <= paddle+width/2) {
            switch (d->kind) {
            case WIDE: wide = 480; resize_paddle(normal_width()+46); break;
            case SLOW: slow = 320; dirty(0, 0, W, 21); break;
            case LIFE: lives = smaller(9, lives+1); hud(); break;
            case BARRIER: barrier = true; dirty(0, H-10, W, 10); break;
            }
            score += 50;
            cue(CLEAR);
            d->kind = 0;
        } else if (d->y >= H-7)
            d->kind = 0;
    }
}

void game_pointer(int u, int w, bool pressed)
{
    if (horizontal())
        return;
    move(u*W/w);
    if (pressed && serve) {
        game_key(' ');
        dirty(0, H-34, W, 34);
    }
}

void game_key(unsigned key)
{
    if (key == CIEL_KEY_LEFT || key == 'a' || key == CIEL_KEY_RIGHT || key == 'd') {
        speed = 6*horizontal();
        move(paddle+speed);
    }
    if (key == ' ' && serve) {
        serve = false;
        dirty(0, 0, W, 21);
        hud();
        cue(SERVE);
    }
}

static bool impact(int old_y)
{
    for (int j = 0; j < ROWS; j++) {
        int by = 22+j*18;
        if (y+R < by || y-R >= by+15)
            continue;
        for (int i = 0; i < COLS; i++) {
            int bx = 13+i*40;
            if (!bricks[j][i] || x+R < bx || x-R >= bx+37)
                continue;
            if (old_y+R < by || old_y-R >= by+15)
                vy = -vy;
            else
                vx = -vx;
            cue(BREAK);
            bricks[j][i] = 0;
            dirty(bx, by, 37, 15);
            score += 10*level*(++chain);
            if (!--until_drop) {
                until_drop = 4+roll(4);
                for (int k = 0; k < 3; k++)
                    if (!drops[k].kind) {
                        drops[k] = (drop_t){1+roll(4), bx+18, by+7};
                        break;
                    }
            }
            if (!--remaining) {
                if (level == STAGES)
                    state = WON;
                else {
                    level++;
                    entry = score;
                    rack();
                    cue(CASCADE);
                }
                save();
            }
            return true;
        }
    }
    return false;
}

bool game_step(void)
{
    int dir = horizontal();
    if (dir) {
        speed = dir*bound(dir*speed+2, 6, 13);
        move(paddle+speed);
    } else
        speed = 0;
    if (serve)
        return false;
    bonuses();
    dirty(x-9, y-9, 18, 18);
    /* Keep fractional pixels so even a slowed ball moves on every tick.
     * No collision step exceeds the ball radius. */
    int rate = 96+32*difficulty+4*(level-1);
    if (slow)
        rate = rate*2/3;
    while (rate > 0) {
        int step = smaller(rate, 100);
        rate -= step;
        int old_y = y;
        fx += vx*step;
        fy += vy*step;
        x += fx/100;
        y += fy/100;
        fx %= 100;
        fy %= 100;
        if (x < R || x >= W-R) {
            x = bound(x, R, W-R-1);
            vx = -vx;
        }
        if (y < R) {
            y = R;
            vy = -vy;
        }
        if (vy > 0 && old_y+R < PAD && y+R >= PAD &&
            x >= paddle-width/2-R && x <= paddle+width/2+R) {
            int offset = (x-paddle)*10/width;
            vx = offset ? offset : vx < 0 ? -1 : 1;
            vy = offset > 3 || offset < -3 ? -3 : -4;
            y = PAD-R-1;
            chain = 0;
            cue(BOUNCE);
        } else if (barrier && vy > 0 && y+R >= H-7) {
            barrier = false;
            vy = -vy;
            dirty(0, H-10, W, 10);
            cue(BOUNCE);
        } else if (y > H+R) {
            cue(MISS);
            if (--lives)
                ready();
            else if (retries) {
                retries--;
                lives = 3;
                score = entry;
                rack();
            } else
                state = LOST;
            save();
            return true;
        } else if (impact(old_y)) {
            if (serve || state == WON)
                return true;
            break;
        }
    }
    dirty(x-9, y-9, 18, 18);
    return false;
}

static void plate(ciel_canvas_t *c, int x, int y, int w, int h, unsigned base)
{
    if (c->tx >= x+w || c->ty >= y+h || c->tx+c->width <= x || c->ty+c->height <= y)
        return;
    unsigned dark = ciel_color_midpoint(base, 0x000010);
    unsigned light = ciel_color_midpoint(base, 0xffffff);
    ciel_canvas_fill(c, x, y, w, h, base);
    bevel(c, x, y, w, h, light, ciel_color_midpoint(dark, 0));
    bevel(c, x+1, y+1, w-2, h-2, light, dark);
    if (h >= 10) {
        ciel_canvas_fill(c, x+2, y+2, w-4, h/4, ciel_color_midpoint(light, base));
        ciel_canvas_fill(c, x+2, y+h-3, w-4, 1, dark);
        ciel_canvas_fill(c, x+1, y+1, w/4, 1, 0xffffff);
    }
}

static void space(ciel_canvas_t *c, int x, int y, int w, int h)
{
    static int cache_x, cache_y, cache_w, cache_h;
    static int16_t sx[135], sy[135];
    static uint8_t sflag[135];
    if (cache_x != x || cache_y != y || cache_w != w || cache_h != h) {
        cache_x = x; cache_y = y; cache_w = w; cache_h = h;
        int mw = larger(1, w - 6), mh = larger(1, h - 6);
        for (unsigned i = 1, r = 372; i <= 135; i++) {
            r = r*1664525u+1013904223u;
            sx[i-1] = (int16_t)(x + 3 + (int)((r >> 16) % (unsigned)mw));
            sy[i-1] = (int16_t)(y + 3 + (int)((r & 65535u) % (unsigned)mh));
            sflag[i-1] = (uint8_t)((i % 3 ? 1u : 0u) | (!(i % 21) ? 2u : 0u));
        }
    }
    /* A low-resolution ringed planet in the far corner of the star field. */
    ciel_canvas_fill(c, x, y, w, h, 0x000018);
    int tx0 = c->tx - 2, ty0 = c->ty - 2;
    int tx1 = c->tx + c->width + 2, ty1 = c->ty + c->height + 2;
    for (unsigned i = 0; i < 135; i++) {
        int px = sx[i], py = sy[i];
        if (px < tx0 || px >= tx1 || py < ty0 || py >= ty1)
            continue;
        uint8_t f = sflag[i];
        ciel_canvas_fill(c, px, py, 1, 1, (f & 1u) ? 0x818bb8 : 0xc7ecff);
        if (f & 2u) {
            ciel_canvas_fill(c, px-2, py, 5, 1, 0x647fca);
            ciel_canvas_fill(c, px, py-2, 1, 5, 0x7396de);
            ciel_canvas_fill(c, px, py, 1, 1, 0xffffff);
        }
    }
    int r = smaller(w/11, h/8), cx = x+w*3/4, cy = y+h*2/3;
    if (r <= 0 || c->tx > cx+2*r || c->tx+c->width < cx-2*r ||
        c->ty > cy+r || c->ty+c->height < cy-r)
        return;
    static const unsigned bands[] = {0x445194, 0x333581, 0x39488f, 0x424886,
                                     0x362973, 0x373379, 0x302963, 0x2f2a6b};
    int scale = (40 << 12) / r;
    for (int j = larger(-r,c->ty-cy); j <= r && cy+j < c->ty+c->height; j++) {
        uint32_t *row = c->tile+(cy+j-c->ty)*c->width;
        int b = (j * scale) >> 12;
        int b2 = b * b;
        for (int i = larger(-2*r,c->tx-cx); i < 2*r && i+cx < c->tx+c->width; i++) {
            int a = (i * scale) >> 12, d = a*a+b2, t = b+a/4;
            int ring = a*a+t*t*19;
            unsigned color = 0;
            if (d <= 1600) {
                color = bands[bound((t+42)/11,0,7)];
                if (a+10 > 0 && (a+10)*(a+10)+b2 >= 1200)
                    color = ciel_color_midpoint(color, 0x000018);
                if (a < 0 && d > 1440)
                    color = 0x727fc8;
            }
            if ((d > 1600 || t >= 0) && ring > 2660 && ring < 5830)
                color = ring > 4960 ? 0x57528b : ring > 4190 ? 0x1c204c : 0x817699;
            if (color)
                row[cx+i-c->tx] = color;
        }
    }
}

void game_paint(ciel_canvas_t *c, int u, int v, int w, int h)
{
    static const unsigned colors[] = {0, 0xdc252c, 0xf47e15, 0xffcd00, 0x19be61, 0x107bdb, 0xb34bd0};
    left = u;
    top = v;
    sw = w;
    sh = h;
    space(c, u, v, w, h);
    if (serve && state == PLAYING) {
        const char *text = save_error ? "Save failed - Space to serve" : "Space to serve";
        int len = strlen(text)*8;
        ciel_canvas_text(c, u+(w-len)/2, v+2, len, text, 0xe5edff);
    } else if (slow)
        ciel_canvas_text(c, u+12, v+2, 72, "Slow", 0x70eaff);
    if (barrier)
        plate(c, u, v+(H-7)*h/H, w, 4, 0x14cec7);
    for (int j = 0; j < ROWS; j++)
        for (int i = 0; i < COLS; i++)
            if (bricks[j][i])
                plate(c, u+(13+i*40)*w/W, v+(22+j*18)*h/H, 38*w/W, 16*h/H, colors[bricks[j][i]]);
    int px = u+(paddle-width/2)*w/W, py = v+PAD*h/H, pw = width*w/W;
    static const unsigned metal[] = {0x6c7d90,0xf1ffff,0xffffff,0xd8e2ea,0x96a6bf,0x485479,
                                     0x2a3955,0x657889,0x8795aa,0xbdc7d3,0x727c90,0x222637};
    int ph = 12*h/H;
    for (int i = 0; i < ph; i++)
        ciel_canvas_fill(c, px, py+i, pw, 1, metal[i*12/ph]);
    for (int i = 0; i < 2; i++) {
        int cap = px+i*(pw-12);
        plate(c, cap, py, 12, ph, wide ? 0xffb700 : 0x0969ea);
        ciel_canvas_fill(c, cap+3, py+ph/3, 6, 2, 0xddfcff);
    }
    int bx = u+x*w/W, by = v+y*h/H, r = larger(3, R*smaller(w*10/W,h*10/H)/10);
    static const unsigned gold[] = {0xffa022,0xffe344,0xffffb3,0xffffff,0xbf4304};
    static const char ball[] = "...1111..." ".12222110." ".23332110." "1233321110" "1222211110"
                               "1211111000" "1111110004" ".10000004." ".00000444." "...4444...";
    if (y < H-R)
        sprite(c, bx-r, by-r, 2*r, ball, 10, gold, 0);
    static const unsigned tint[] = {0, 0x1372cb, 0x9142ca, 0xc52946, 0x008a72};
    static const char *symbols[] = {"", "W", "S", "+", "B"};
    for (int i = 0; i < 3; i++) {
        drop_t d = drops[i];
        if (d.kind) {
            int dx = u+d.x*w/W, dy = v+d.y*h/H;
            plate(c, dx-12, dy-7, 24, 14, tint[d.kind]);
            ciel_canvas_text(c, dx-4, dy-8, 8, symbols[d.kind], 0xffffff);
        }
    }
}

ARCADE_MAIN()
