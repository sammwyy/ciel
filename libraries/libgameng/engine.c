#include "internal.h"
#include <ciel/string.h>
#include <string.h>

enum {
    ACT_NEW = 1,
    ACT_REPLAY,
    ACT_UNDO,
    ACT_QUIT,
    ACT_RULES,
    ACT_SOUND,
    ACT_MOTION,
    ACT_VARIANT = 20
};

/* --- Deterministic PRNG --- */
void gameng_rng_seed(gameng_rng_t *rng, uint32_t seed)
{
    rng->state = seed ? seed : 1u;
}

uint32_t gameng_rng_next(gameng_rng_t *rng)
{
    uint32_t x = rng->state ? rng->state : 1u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rng->state = x;
    return x;
}

unsigned gameng_rand_below(gameng_t *eng, unsigned n)
{
    if (!n)
        return 0;
    return gameng_rng_next(&eng->rng) % n;
}

void gameng_shuffle(gameng_t *eng, uint8_t *items, int count)
{
    while (count > 1) {
        unsigned k = gameng_rand_below(eng, (unsigned)count);
        uint8_t tmp = items[--count];
        items[count] = items[k];
        items[k] = tmp;
    }
}

/* --- Generic State-Snapshot Undo Ring Buffer --- */
void gameng_undo_attach(gameng_t *eng, void *state, size_t size, void *slots, unsigned capacity)
{
    eng->undo.state = state;
    eng->undo.size = size;
    eng->undo.slots = (uint8_t *)slots;
    eng->undo.capacity = capacity;
    eng->undo.cursor = 0;
    eng->undo.depth = 0;
}

void gameng_undo_clear(gameng_t *eng)
{
    eng->undo.cursor = 0;
    eng->undo.depth = 0;
}

void gameng_undo_push(gameng_t *eng)
{
    if (eng->undo.state && eng->undo.slots && eng->undo.size && eng->undo.capacity) {
        memcpy(eng->undo.slots + eng->undo.cursor * eng->undo.size, eng->undo.state, eng->undo.size);
        eng->undo.cursor = (eng->undo.cursor + 1u) % eng->undo.capacity;
        if (eng->undo.depth < eng->undo.capacity)
            eng->undo.depth++;
    }
    eng->moves++;
    eng->status = NULL;
}

bool gameng_undo_pop(gameng_t *eng)
{
    if (!eng->undo.depth || !eng->undo.state || !eng->undo.slots || !eng->undo.size)
        return false;
    eng->undo.cursor = (eng->undo.cursor + eng->undo.capacity - 1u) % eng->undo.capacity;
    memcpy(eng->undo.state, eng->undo.slots + eng->undo.cursor * eng->undo.size, eng->undo.size);
    eng->undo.depth--;
    if (eng->moves)
        eng->moves--;
    eng->result = NULL;
    eng->status = NULL;
    if (eng->cfg.on_undo)
        eng->cfg.on_undo(eng, eng->user);
    return true;
}

/* --- Animation & Easing --- */
void gameng_animate(gameng_t *eng, int frames)
{
    eng->anim_frames = eng->anim_duration = eng->animate_on && frames > 0 ? frames : 0;
}

int gameng_anim_slide(const gameng_t *eng, int from, int to)
{
    if (!eng->anim_frames || eng->anim_duration <= 0)
        return to;
    return to + (from - to) * eng->anim_frames * eng->anim_frames /
                (eng->anim_duration * eng->anim_duration);
}

int gameng_anim_lerp(const gameng_t *eng, int from, int to)
{
    if (!eng->anim_frames || eng->anim_duration <= 0)
        return to;
    return to + (from - to) * eng->anim_frames / eng->anim_duration;
}

/* --- State & Damage --- */
void gameng_set_status(gameng_t *eng, const char *text)
{
    eng->status = text;
    gameng_damage_status(eng);
}

void gameng_set_result(gameng_t *eng, const char *text)
{
    eng->result = text;
    gameng_damage_status(eng);
}

void gameng_quit(gameng_t *eng) { eng->quit = true; }

void gameng_reset(gameng_t *eng)
{
    gameng_undo_clear(eng);
    eng->moves = 0;
    eng->status = NULL;
    eng->result = NULL;
    eng->help_open = false;
    eng->anim_frames = eng->anim_duration = 0;
    gameng_rng_seed(&eng->rng, eng->deal);
    if (eng->cfg.on_init)
        eng->cfg.on_init(eng, eng->user, eng->option);
    gameng_damage_all(eng);
}

void gameng_start(gameng_t *eng, int option)
{
    eng->option = option;
    gameng_rng_seed(&eng->rng, eng->deal);
    (void)gameng_rng_next(&eng->rng);
    eng->deal = eng->rng.state;
    gameng_reset(eng);
}

void gameng_sfx_phrase(gameng_t *eng, const gameng_phrase_t *phrase)
{
    if (eng->sound_on && !eng->headless)
        gameng_audio_play_phrase(phrase);
}

void gameng_sfx_sweep(gameng_t *eng, const gameng_sweep_t *sweep)
{
    if (eng->sound_on && !eng->headless)
        gameng_audio_play_sweep(sweep);
}

void gameng_sfx_quiet(gameng_t *eng)
{
    (void)eng;
    gameng_audio_quiet();
}

void gameng_headless_init(gameng_t *eng, const gameng_config_t *cfg, void *user, uint32_t seed)
{
    memset(eng, 0, sizeof(*eng));
    eng->cfg = *cfg;
    eng->user = user;
    eng->deal = seed ? seed : 1u;
    eng->sound_on = false;
    eng->animate_on = false;
    eng->headless = true;
    gameng_query_accel(&eng->accel);
}

#ifdef GAMENG_HOST

bool gameng_query_accel(gameng_accel_t *out)
{
    if (!out)
        return false;
    memset(out, 0, sizeof(*out));
    strcpy(out->renderer, "host");
    return false;
}

void gameng_damage(gameng_t *eng, int x, int y, int w, int h)
{
    (void)eng; (void)x; (void)y; (void)w; (void)h;
}

void gameng_damage_all(gameng_t *eng) { (void)eng; }
void gameng_damage_status(gameng_t *eng) { (void)eng; }

int gameng_run(const gameng_config_t *cfg, void *user)
{
    (void)cfg; (void)user;
    return 0;
}

#else

bool gameng_query_accel(gameng_accel_t *out)
{
    if (!out)
        return false;
    memset(out, 0, sizeof(*out));
    ciel_scanout_stats_t scanout;
    ciel_frame_stats_t frame;
    bool ok = false;
    if (!ciel_ioctl(0, CIEL_IOCTL_SCANOUT_STATS, (uintptr_t)&scanout)) {
        memcpy(out->renderer, scanout.renderer, sizeof(out->renderer));
        out->renderer[sizeof(out->renderer) - 1] = '\0';
        out->hardware_cursor = scanout.hardware_cursor != 0;
        out->dma_pixels = scanout.dma_pixels;
        out->fills = scanout.fills;
        out->copies = scanout.copies;
        out->hardware_accel = scanout.dma_pixels > 0 || scanout.fills > 0 ||
                              scanout.copies > 0 ||
                              strcmp(out->renderer, "SVGA") == 0;
        ok = true;
    }
    if (!ciel_ioctl(0, CIEL_IOCTL_FRAME_STATS, (uintptr_t)&frame)) {
        out->write_combining = frame.write_combining != 0;
        out->frames = frame.frames;
        out->compose_ms = frame.compose_ms;
        out->present_ms = frame.present_ms;
        ok = true;
    }
    return ok;
}

void gameng_damage(gameng_t *eng, int x, int y, int w, int h)
{
    if (!eng || eng->headless || !eng->running)
        return;
    ciel_widget_invalidate(&eng->ui, eng->origin_x + x, eng->origin_y + y, w, h);
}

void gameng_damage_all(gameng_t *eng)
{
    if (!eng || eng->headless || !eng->running)
        return;
    eng->ui.dirty = true;
}

void gameng_damage_status(gameng_t *eng)
{
    if (!eng || eng->headless || !eng->running)
        return;
    ciel_widget_invalidate(&eng->ui, 0, (int)eng->ui.height - 24, (int)eng->ui.width, 24);
}

static unsigned key_to_btn(unsigned k)
{
    switch (k) {
    case CIEL_KEY_LEFT: case 'a': case 'A': return GAMENG_BTN_LEFT;
    case CIEL_KEY_RIGHT: case 'd': case 'D': return GAMENG_BTN_RIGHT;
    case CIEL_KEY_UP: case 'w': case 'W': return GAMENG_BTN_UP;
    case CIEL_KEY_DOWN: case 's': case 'S': return GAMENG_BTN_DOWN;
    case ' ': case CIEL_KEY_ENTER: return GAMENG_BTN_ACTION;
    case 'z': case 'Z': return GAMENG_BTN_ALT;
    default: return 0;
    }
}

static void sync_pacing(gameng_t *eng)
{
    bool audio_busy = gameng_audio_stream();
    bool anim_busy = eng->anim_frames > 0 || eng->cfg.on_update != NULL;
    bool need_timer = audio_busy || (anim_busy && !eng->cfg.vsync);
    bool need_vsync = anim_busy && eng->cfg.vsync;
    unsigned interval = eng->cfg.tick_ms ? eng->cfg.tick_ms : 25u;

    if (eng->timer_active != need_timer) {
        ciel_gui_timer(eng->ui.handle, need_timer ? interval : 0);
        eng->timer_active = need_timer;
    }
    if (need_vsync && !eng->frame_pending) {
        if (!ciel_ioctl(0, CIEL_IOCTL_REQUEST_FRAME, eng->ui.handle))
            eng->frame_pending = true;
        else if (!eng->timer_active) {
            ciel_gui_timer(eng->ui.handle, interval);
            eng->timer_active = true;
        }
    }
}

static void advance_tick(gameng_t *eng, unsigned dt_ms)
{
    if (eng->anim_frames > 0) {
        eng->anim_frames--;
        gameng_damage(eng, 0, 0, eng->cfg.width, eng->cfg.height);
    }
    if (eng->cfg.on_update && eng->cfg.on_update(eng, eng->user, dt_ms))
        gameng_damage(eng, 0, 0, eng->cfg.width, eng->cfg.height);
    sync_pacing(eng);
}

static ciel_dialog_t help_dialog(const gameng_t *eng)
{
    int x = eng->origin_x + gameng_max(4, (eng->cfg.width - 448) / 2);
    int y = eng->origin_y + gameng_max(28, (eng->cfg.height - 166) / 2);
    return (ciel_dialog_t){{x, y, 448, 166}, eng->cfg.title, NULL, "Close"};
}

static void on_action(ciel_widget_view_t *v, unsigned id, void *ctx)
{
    gameng_t *eng = (gameng_t *)ctx;
    if (id >= ACT_VARIANT) {
        gameng_start(eng, (int)(id - ACT_VARIANT));
    } else if (id == ACT_NEW) {
        gameng_start(eng, eng->option);
    } else if (id == ACT_REPLAY) {
        gameng_reset(eng);
    } else if (id == ACT_UNDO) {
        gameng_undo_pop(eng);
    } else if (id == ACT_SOUND) {
        eng->sound_on = !eng->sound_on;
        if (!eng->sound_on)
            gameng_audio_quiet();
    } else if (id == ACT_MOTION) {
        eng->animate_on = !eng->animate_on;
        eng->anim_frames = 0;
    } else if (id == ACT_QUIT) {
        eng->quit = true;
    } else if (id == ACT_RULES) {
        eng->help_open = true;
    }
    v->dirty = true;
}

static void on_paint(ciel_widget_view_t *v, ciel_canvas_t *canvas, void *ctx)
{
    gameng_t *eng = (gameng_t *)ctx;
    int w = (int)v->width, h = (int)v->height;
    int pw = eng->cfg.width, ph = eng->cfg.height;
    uint32_t ink = canvas->theme->foreground;

    if (w < pw || h < ph + 48) {
        ciel_canvas_text(canvas, 12, 40, gameng_max(0, w - 24), "Enlarge the window to play", ink);
        return;
    }
    eng->origin_x = (w - pw) / 2;
    eng->origin_y = (h - ph) / 2;
    ciel_canvas_fill(canvas, 0, 24, w, h - 48, eng->cfg.background);

    gameng_gfx_t area = { .canvas = *canvas };
    area.canvas.tx -= eng->origin_x;
    area.canvas.ty -= eng->origin_y;
    if (eng->cfg.on_draw && gameng_visible(&area, 0, 0, pw, ph))
        eng->cfg.on_draw(eng, &area, eng->user);

    gameng_gfx_t screen = { .canvas = *canvas };
    gameng_bevel(&screen, 3, h - 22, 100, 20, canvas->theme->border, 0xffffff);
    gameng_text_clipped(&screen, 9, h - 20, 90, eng->cfg.title, ink);
    const char *msg = eng->result ? eng->result : eng->status ? eng->status : eng->cfg.tip;
    if (msg)
        gameng_text_clipped(&screen, 112, h - 20, gameng_max(0, w - 117), msg, ink);

    if (eng->help_open) {
        ciel_dialog_t d = help_dialog(eng);
        ciel_canvas_dialog(canvas, d);
        for (int i = 0; i < 3; i++)
            if (eng->cfg.rules[i])
                gameng_text(&screen, d.box.x + 14, d.box.y + 39 + 22 * i, eng->cfg.rules[i], ink);
    }
}

int gameng_run(const gameng_config_t *cfg, void *user)
{
    if (!cfg || !cfg->title || cfg->width <= 0 || cfg->height <= 0)
        return 1;

    static gameng_t eng;
    memset(&eng, 0, sizeof(eng));
    eng.cfg = *cfg;
    eng.user = user;
    eng.sound_on = true;
    eng.animate_on = true;
    if (!eng.cfg.tick_ms)
        eng.cfg.tick_ms = 25u;
    if (!eng.cfg.drag_threshold)
        eng.cfg.drag_threshold = 8;

    ciel_system_info_t sys;
    eng.deal = !ciel_sysinfo(&sys) ? (sys.uptime_ms | 1u) : 1u;
    gameng_query_accel(&eng.accel);

    if (ciel_widget_open(&eng.ui, cfg->title, (unsigned)(cfg->width + 4),
                         (unsigned)(cfg->height + 72)) < 0)
        return 1;
    eng.running = true;
    eng.ui.on_paint = on_paint;
    eng.ui.on_action = on_action;
    eng.ui.context = &eng;

    ciel_menu_item_t actions[4] = {
        { "New game    F2", ACT_NEW, false, false },
        { "Restart     R",  ACT_REPLAY, false, false },
        { "Undo        U",  ACT_UNDO, false, false },
        { "Exit",           ACT_QUIT, false, false },
    };
    ciel_menu_item_t options[5] = {
        { "Sound       M",  ACT_SOUND, false, false },
        { "Animations",     ACT_MOTION, false, false },
        { NULL,             ACT_VARIANT, false, false },
        { NULL,             ACT_VARIANT + 1, false, false },
        { NULL,             ACT_VARIANT + 2, false, false },
    };
    ciel_menu_item_t help_items[1] = {
        { "How to play", ACT_RULES, false, false },
    };
    ciel_menu_t menus[3] = {
        CIEL_MENU("Game", actions),
        CIEL_MENU("Options", options),
        CIEL_MENU("Help", help_items),
    };
    if (cfg->options[0]) {
        unsigned opt_count = 2;
        for (int i = 0; i < 3 && cfg->options[i]; i++) {
            options[2 + i].label = cfg->options[i];
            opt_count++;
        }
        menus[1].count = opt_count;
    } else {
        menus[1].count = 2;
    }
    ciel_widget_menus(&eng.ui, menus, 3);
    if (cfg->key_edges)
        ciel_ioctl(0, CIEL_IOCTL_WINDOW_KEY_EDGES, eng.ui.handle);

    gameng_start(&eng, 0);

    int drag_x = 0, drag_y = 0;
    bool tracking = false;

    while (!eng.quit) {
        if (!eng.sound_on)
            gameng_audio_quiet();
        options[0].checked = eng.sound_on;
        options[1].checked = eng.animate_on;
        for (int i = 0; i < 3; i++)
            options[2 + i].checked = (i == eng.option);
        actions[2].disabled = !cfg->enable_undo || !eng.undo.depth;

        if (ciel_widget_flush(&eng.ui))
            break;
        sync_pacing(&eng);

        ciel_gui_event_t e;
        if (ciel_widget_read(&eng.ui, &e) != 1 || e.type == CIEL_GUI_CLOSE)
            break;

        if (e.type == CIEL_GUI_FRAME) {
            eng.frame_pending = false;
            unsigned dt = eng.last_frame_ms ? (e.code - eng.last_frame_ms) : eng.cfg.tick_ms;
            if (dt > 100u)
                dt = eng.cfg.tick_ms;
            eng.last_frame_ms = e.code;
            advance_tick(&eng, dt);
            continue;
        }
        if (e.type == CIEL_GUI_TIMER) {
            advance_tick(&eng, eng.cfg.tick_ms);
            continue;
        }
        if (e.type == CIEL_GUI_BLUR) {
            gameng_audio_quiet();
            eng.held_keys = 0;
            eng.anim_frames = 0;
            eng.ui.dirty = true;
        }
        if (e.type == CIEL_GUI_BLUR || e.type == CIEL_GUI_RESIZE)
            tracking = false;
        if (eng.help_open && e.type != CIEL_GUI_RESIZE) {
            if (ciel_dialog_event(help_dialog(&eng), &e) != CIEL_DIALOG_WAIT) {
                eng.help_open = false;
                eng.ui.dirty = true;
            }
            continue;
        }
        if (ciel_widget_event(&eng.ui, &e) || eng.ui.menu.open >= 0)
            continue;
        if ((int)eng.ui.width < cfg->width || (int)eng.ui.height < cfg->height + 48)
            continue;

        if (e.type == CIEL_GUI_KEY_RELEASE) {
            unsigned k = e.ch ? e.ch : e.code;
            eng.held_keys &= ~key_to_btn(k);
            continue;
        }
        if (e.type == CIEL_GUI_KEY) {
            tracking = false;
            unsigned k = e.ch ? e.ch : e.code;
            eng.held_keys |= key_to_btn(k);
            if (k == CIEL_KEY_F2 || k == 'r' || (k == 'u' && cfg->enable_undo)) {
                on_action(&eng.ui, k == 'u' ? ACT_UNDO : k == 'r' ? ACT_REPLAY : ACT_NEW, &eng);
            } else if (k == 'm') {
                on_action(&eng.ui, ACT_SOUND, &eng);
            } else if (cfg->on_key) {
                cfg->on_key(&eng, user, k, e.mods);
                eng.ui.dirty = true;
            }
        } else if (e.type == CIEL_GUI_MOUSE) {
            int x = e.x - eng.origin_x, y = e.y - eng.origin_y;
            if (e.code) {
                unsigned btns = 0;
                if (e.code & CIEL_GUI_MOUSE_LEFT)
                    btns |= GAMENG_MOUSE_LEFT;
                if (e.code & CIEL_GUI_MOUSE_RIGHT)
                    btns |= GAMENG_MOUSE_RIGHT;
                if (!eng.result && cfg->on_click && gameng_inside(x, y, 0, 0, cfg->width, cfg->height)) {
                    cfg->on_click(&eng, user, x, y, btns);
                    eng.ui.dirty = true;
                }
                drag_x = x;
                drag_y = y;
                tracking = cfg->enable_drag && (btns & GAMENG_MOUSE_LEFT);
            } else if (tracking && (e.mods & (CIEL_GUI_MOUSE_LEFT << 8))) {
                tracking = false;
                if (!eng.result && cfg->on_click &&
                    gameng_abs(x - drag_x) + gameng_abs(y - drag_y) > eng.cfg.drag_threshold &&
                    gameng_inside(x, y, 0, 0, cfg->width, cfg->height)) {
                    cfg->on_click(&eng, user, x, y, GAMENG_MOUSE_LEFT);
                    eng.ui.dirty = true;
                }
            }
        }
    }

    gameng_audio_quiet();
    ciel_widget_close(&eng.ui);
    eng.running = false;
    return 0;
}

#endif
