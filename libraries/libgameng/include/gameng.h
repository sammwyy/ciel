#ifndef GAMENG_H
#define GAMENG_H

#include <ciel/widgets.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Directional and action button bits tracked via key press/release edges. */
enum {
    GAMENG_BTN_LEFT   = 1u << 0,
    GAMENG_BTN_RIGHT  = 1u << 1,
    GAMENG_BTN_UP     = 1u << 2,
    GAMENG_BTN_DOWN   = 1u << 3,
    GAMENG_BTN_ACTION = 1u << 4,
    GAMENG_BTN_ALT    = 1u << 5
};

/* Mouse button bits passed to on_click / on_drag. */
enum {
    GAMENG_MOUSE_LEFT  = 1u << 0,
    GAMENG_MOUSE_RIGHT = 1u << 1
};

/* Flags for gameng_blit(). */
enum {
    GAMENG_BLIT_ALPHA  = 1u << 0, /* blend ARGB8888 alpha channel */
    GAMENG_BLIT_KEY    = 1u << 1, /* skip pixels whose alpha byte is 0 */
    GAMENG_BLIT_FLIP_X = 1u << 2,
    GAMENG_BLIT_FLIP_Y = 1u << 3
};

/* Hardware scanout and compositor acceleration snapshot. */
typedef struct {
    char renderer[20];
    bool hardware_accel;
    bool hardware_cursor;
    bool write_combining;
    uint32_t frames;
    uint32_t compose_ms;
    uint32_t present_ms;
    uint32_t dma_pixels;
    uint32_t fills;
    uint32_t copies;
} gameng_accel_t;

/* Tile-clipped 2D drawing target (zero extra framebuffer allocation). */
typedef struct {
    ciel_canvas_t canvas;
} gameng_gfx_t;

/* Deterministic per-engine PRNG (xorshift32). */
typedef struct {
    uint32_t state;
} gameng_rng_t;

/* Generic state-snapshot undo ring buffer owned by the game. */
typedef struct {
    void *state;
    uint8_t *slots;
    size_t size;
    unsigned capacity;
    unsigned cursor;
    unsigned depth;
} gameng_undo_t;

/* SoundFont MIDI phrase with optional filtered noise/rustle burst. */
typedef struct {
    uint8_t program;
    uint8_t velocity;
    uint8_t length;
    uint8_t spacing;
    uint8_t noise;
    uint8_t keys[5];
} gameng_phrase_t;

/* Zero-asset procedural triangle-wave pitch sweep + noise synthesizer. */
typedef struct {
    int start_hz;
    int end_hz;
    int duration_ms;
    int level;
    int noise;
} gameng_sweep_t;

typedef struct gameng gameng_t;

typedef struct {
    const char *title;
    const char *tip;
    const char *rules[3];
    const char *options[3];
    int width;
    int height;
    uint32_t background;
    unsigned tick_ms;      /* fixed tick interval (default 25 ms) */
    bool vsync;            /* use compositor-synced CIEL_GUI_FRAME when animating */
    bool key_edges;        /* opt into key press/release tracking */
    bool enable_undo;      /* show Undo action in Game menu */
    bool enable_drag;      /* emit second click when dragging past threshold */
    int drag_threshold;    /* Manhattan px threshold (default 8) */

    void (*on_init)(gameng_t *eng, void *user, int option);
    bool (*on_update)(gameng_t *eng, void *user, unsigned dt_ms);
    void (*on_draw)(gameng_t *eng, gameng_gfx_t *g, void *user);
    void (*on_click)(gameng_t *eng, void *user, int x, int y, unsigned buttons);
    void (*on_key)(gameng_t *eng, void *user, unsigned key, unsigned mods);
    void (*on_undo)(gameng_t *eng, void *user);
} gameng_config_t;

struct gameng {
    gameng_config_t cfg;
    void *user;
    gameng_rng_t rng;
    gameng_undo_t undo;
    gameng_accel_t accel;

    int option;
    unsigned moves;
    const char *status;
    const char *result;

    unsigned deal;
    unsigned held_keys;
    unsigned last_frame_ms;
    int origin_x, origin_y;
    int anim_frames, anim_duration;
    bool sound_on;
    bool animate_on;
    bool running;
    bool quit;
    bool help_open;
    bool timer_active;
    bool frame_pending;
    bool headless;
    ciel_widget_view_t ui;
};

/* --- Acceleration & Capabilities --- */
bool gameng_query_accel(gameng_accel_t *out);

/* --- Engine Lifecycle --- */
int gameng_run(const gameng_config_t *cfg, void *user);
void gameng_headless_init(gameng_t *eng, const gameng_config_t *cfg, void *user, uint32_t seed);
void gameng_start(gameng_t *eng, int option);
void gameng_reset(gameng_t *eng);
void gameng_quit(gameng_t *eng);

/* --- State, Status & Dirty-Tile Damage --- */
void gameng_set_status(gameng_t *eng, const char *text);
void gameng_set_result(gameng_t *eng, const char *text);
void gameng_damage(gameng_t *eng, int x, int y, int w, int h);
void gameng_damage_all(gameng_t *eng);
void gameng_damage_status(gameng_t *eng);

/* --- Undo Ring Buffer --- */
void gameng_undo_attach(gameng_t *eng, void *state, size_t size, void *slots, unsigned capacity);
void gameng_undo_push(gameng_t *eng);
bool gameng_undo_pop(gameng_t *eng);
void gameng_undo_clear(gameng_t *eng);
static inline unsigned gameng_undo_depth(const gameng_t *eng) { return eng->undo.depth; }

/* --- Deterministic PRNG --- */
void gameng_rng_seed(gameng_rng_t *rng, uint32_t seed);
uint32_t gameng_rng_next(gameng_rng_t *rng);
unsigned gameng_rand_below(gameng_t *eng, unsigned n);
void gameng_shuffle(gameng_t *eng, uint8_t *items, int count);

/* --- Animation & Easing (integer, zero FPU) --- */
void gameng_animate(gameng_t *eng, int frames);
static inline int gameng_anim_frames(const gameng_t *eng) { return eng->anim_frames; }
int gameng_anim_slide(const gameng_t *eng, int from, int to);
int gameng_anim_lerp(const gameng_t *eng, int from, int to);

/* --- Input Helpers --- */
static inline unsigned gameng_held(const gameng_t *eng) { return eng->held_keys; }
static inline bool gameng_inside(int x, int y, int rx, int ry, int rw, int rh)
{
    return x >= rx && y >= ry && x < rx + rw && y < ry + rh;
}
static inline int gameng_min(int a, int b) { return a < b ? a : b; }
static inline int gameng_max(int a, int b) { return a > b ? a : b; }
static inline int gameng_abs(int v) { return v < 0 ? -v : v; }
static inline int gameng_clamp(int v, int lo, int hi) { return gameng_min(gameng_max(v, lo), hi); }

/* --- Accelerated Tile-Clipped 2D Graphics --- */
static inline bool gameng_visible(const gameng_gfx_t *g, int x, int y, int w, int h)
{
    return x + w > g->canvas.tx && y + h > g->canvas.ty &&
           x < g->canvas.tx + g->canvas.width && y < g->canvas.ty + g->canvas.height;
}
void gameng_pixel(gameng_gfx_t *g, int x, int y, uint32_t color);
void gameng_pixel_alpha(gameng_gfx_t *g, int x, int y, uint32_t color, uint8_t alpha);
void gameng_fill(gameng_gfx_t *g, int x, int y, int w, int h, uint32_t color);
void gameng_fill_alpha(gameng_gfx_t *g, int x, int y, int w, int h, uint32_t color, uint8_t alpha);
void gameng_frame(gameng_gfx_t *g, int x, int y, int w, int h, uint32_t color);
void gameng_bevel(gameng_gfx_t *g, int x, int y, int w, int h, uint32_t light, uint32_t dark);
void gameng_gradient(gameng_gfx_t *g, int x, int y, int w, int h, uint32_t top, uint32_t bottom);
void gameng_line(gameng_gfx_t *g, int x0, int y0, int x1, int y1, uint32_t color);
void gameng_disc(gameng_gfx_t *g, int cx, int cy, int r, uint32_t color);
void gameng_round_rect(gameng_gfx_t *g, int x, int y, int w, int h, uint32_t color);
void gameng_blit(gameng_gfx_t *g, int x, int y, int w, int h,
                 const uint32_t *pixels, unsigned src_w, unsigned src_h, unsigned flags);
void gameng_sprite(gameng_gfx_t *g, int x, int y, int side, const char *rows,
                   int n, const uint32_t *palette, int rotation);
void gameng_text(gameng_gfx_t *g, int x, int y, const char *text, uint32_t color);
void gameng_text_bold(gameng_gfx_t *g, int x, int y, const char *text, uint32_t color);
void gameng_text_clipped(gameng_gfx_t *g, int x, int y, int max_w, const char *text, uint32_t color);
void gameng_number(gameng_gfx_t *g, int x, int y, int value, uint32_t color);
unsigned gameng_text_width(const gameng_gfx_t *g, const char *text);

/* --- Game Audio (SoundFont MIDI phrases + procedural synth sweeps) --- */
void gameng_sfx_phrase(gameng_t *eng, const gameng_phrase_t *phrase);
void gameng_sfx_sweep(gameng_t *eng, const gameng_sweep_t *sweep);
void gameng_sfx_quiet(gameng_t *eng);

#ifdef __cplusplus
}
#endif

#endif
