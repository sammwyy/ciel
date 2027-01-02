#define ARCADE_IMPL 1
#include "arcade.h"
#include <ciel/msgbox.h>
#include <ciel/string.h>

enum { TOP = CIEL_MENU_HEIGHT+6, EDGE = 6, FOOT = 28 };
enum { NEW = 1, PAUSE, QUIT, MUSIC, EFFECTS, MUTE, VOLUME, HELP, RECORD, START };
static ciel_widget_view_t ui;
static unsigned seed, best, dialog, previous_music, previous_fx;
static bool quit;
static unsigned held;
static int slider = -1;
static char config[CIEL_PATH_MAX];
static arcade_state_t st = { .music = 70, .effects = 85 };
static const arcade_app_t *cur;

arcade_state_t *arcade_state(void) { return &st; }

#define score (st.score)
#define level (st.level)
#define state (st.state)
#define status (st.status)
#define music (st.music)
#define effects (st.effects)
#define muted (st.muted)

#define ITEM(label, id) {label, id, false, false}
static ciel_menu_item_t games[] = {
    ITEM("New game    F2", NEW), ITEM("Pause        P", PAUSE), ITEM("Exit", QUIT)
};
static ciel_menu_item_t options[] = {
    ITEM("Music", MUSIC), ITEM("Sound effects", EFFECTS), ITEM("Mute          M", MUTE),
    ITEM("Volume...", VOLUME)
};
static const ciel_menu_item_t help[] = {
    ITEM("How to play", HELP), ITEM("Best score", RECORD)
};
#undef ITEM
static const ciel_menu_t menus[] = {
    CIEL_MENU("Game", games), CIEL_MENU("Options", options), CIEL_MENU("Help", help)
};

/* Track aliases separately so releasing A while Left is held keeps moving. */
static unsigned direction(unsigned key)
{
    switch (key) {
    case CIEL_KEY_LEFT: return 1;
    case 'a': return 2;
    case CIEL_KEY_RIGHT: return 4;
    case 'd': return 8;
    case CIEL_KEY_DOWN: return 16;
    case 's': return 32;
    default: return 0;
    }
}

int horizontal(void) { return !!(held & 12) - !!(held & 3); }
bool lowering(void) { return (held & 48) != 0; }
void clear_motion(void) { held = 0; }

unsigned roll(unsigned limit)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed % limit;
}

static void preferences(bool save)
{
    if (!*config)
        return;
    unsigned values[] = {best, music, effects};
    int fd = ciel_open(config);
    if (save && (fd >= 0 || fd == CIEL_ERR_NOT_FOUND))
        ciel_replace_file(config, fd < 0 ? -1 : fd, values, sizeof(values));
    else if (!save && fd >= 0 && ciel_read(fd, values, sizeof(values)) == sizeof(values) &&
             values[1] <= 100 && values[2] <= 100) {
        best = values[0];
        music = values[1];
        effects = values[2];
    }
    if (fd >= 0)
        ciel_close(fd);
}

void damage(int x, int y, int w, int h)
{
    ciel_widget_invalidate(&ui, x, y, w, h);
}

void bevel(ciel_canvas_t *c, int x, int y, int w, int h, unsigned light, unsigned dark)
{
    ciel_canvas_fill(c, x, y, w, 1, light);
    ciel_canvas_fill(c, x, y, 1, h, light);
    ciel_canvas_fill(c, x+1, y+h-1, w-1, 1, dark);
    ciel_canvas_fill(c, x+w-1, y+1, 1, h-1, dark);
}

/* Square, indexed sprites, painted into just the visible part of the tile. */
void sprite(ciel_canvas_t *c, int x, int y, int side, const char *rows,
            int n, const unsigned *palette, int rotation)
{
    int end = smaller(side, c->tx+c->width-x);
    if (end <= 0 || x >= c->tx+c->width)
        return;
    for (int j = larger(0, c->ty-y); j < side && j+y < c->ty+c->height; j++) {
        uint32_t *row = c->tile+(j+y-c->ty)*c->width;
        for (int i = larger(0, c->tx-x); i < end; i++) {
            int a = i*n/side, b = j*n/side;
            int u = rotation&1 ? b : a, v = rotation&1 ? a : b;
            if (rotation&2)
                u = n-1-u;
            if (rotation == 1 || rotation == 2)
                v = n-1-v;
            char id = rows[v*n+u];
            if (id != '.')
                row[i+x-c->tx] = palette[id-'0'];
        }
    }
}

static void play(bool restart)
{
    clear_motion();
    bool fresh = restart || state == READY || state == LOST || state == WON;
    if (fresh && cur->game->campaign) {
        sound_stop();
        dialog = START;
        slider = !restart && cur->game->campaign->resume ? 0 : 2;
        ui.dirty = true;
        return;
    }
    if (fresh && state != READY) {
        score = 0;
        level = 1;
        cur->reset();
    }
    state = !fresh && state == PLAYING ? PAUSED : PLAYING;
    ui.dirty = true;
    if (state == PLAYING) {
        ciel_widget_flush(&ui);
        sound_start(fresh);
    } else
        sound_stop();
    ciel_gui_timer(ui.handle, state == PLAYING ? TICK_MS : 0);
}

static void action(ciel_widget_view_t *v, unsigned id, void *unused)
{
    (void)unused;
    switch (id) {
    case NEW: play(true); break;
    case PAUSE: play(false); break;
    case QUIT: quit = true; break;
    case MUSIC: music = music ? 0 : 70; muted = false; break;
    case EFFECTS: effects = effects ? 0 : 85; muted = false; break;
    case MUTE: muted = !muted; break;
    case HELP: {
        char body[320];
        size_t n = 0;
        ciel_strlcpy(body, cur->game->goal ? cur->game->goal : "", sizeof(body));
        n = strlen(body);
        ciel_strlcpy(body + n, "\n", sizeof(body) - n);
        n = strlen(body);
        ciel_strlcpy(body + n, cur->game->controls ? cur->game->controls : "", sizeof(body) - n);
        n = strlen(body);
        ciel_strlcpy(body + n, "\nF2: new game   P: pause   M: mute", sizeof(body) - n);
        if (cur->game->track && *cur->game->track) {
            n = strlen(body);
            ciel_strlcpy(body + n, "\n\n", sizeof(body) - n);
            n = strlen(body);
            ciel_strlcpy(body + n, cur->game->track, sizeof(body) - n);
        }
        ciel_msgbox(cur->game->name, body, CIEL_MB_OK, CIEL_MB_ICON_INFO);
        break;
    }
    case RECORD: {
        char body[96], num[12];
        ciel_u32(num, best);
        ciel_strlcpy(body, cur->game->name, sizeof(body));
        size_t n = strlen(body);
        ciel_strlcpy(body + n, "\nBest score: ", sizeof(body) - n);
        n = strlen(body);
        ciel_strlcpy(body + n, num, sizeof(body) - n);
        ciel_msgbox("Best Score", body, CIEL_MB_OK, CIEL_MB_ICON_INFO);
        break;
    }
    default:
        dialog = id;
        previous_music = music;
        previous_fx = effects;
        slider = 0;
        break;
    }
    v->dirty = true;
}

static ciel_dialog_t box(void)
{
    int width = smaller(336, (int)ui.width-8);
    return (ciel_dialog_t){{((int)ui.width-width)/2, ((int)ui.height-172)/2, width, 172},
           dialog == START ? "Start game" : "Volume",
           dialog == START ? "Play" : "OK", "Cancel"};
}

static void dialog_event(const ciel_gui_event_t *e)
{
    ciel_box_t b = box().box;
    int choice = e->type == CIEL_GUI_KEY && e->code == CIEL_KEY_ENTER ?
                 CIEL_DIALOG_ACCEPT : ciel_dialog_event(box(), e);
    if (dialog == START) {
        int first = cur->game->campaign->resume ? 0 : 1;
        if (e->type == CIEL_GUI_KEY) {
            if (e->code == CIEL_KEY_UP)
                slider = slider == first ? 3 : slider-1;
            if (e->code == CIEL_KEY_DOWN || e->code == CIEL_KEY_TAB)
                slider = slider == 3 ? first : slider+1;
            if (e->ch == ' ')
                choice = CIEL_DIALOG_ACCEPT;
        }
        if (e->type == CIEL_GUI_MOUSE && (e->code & CIEL_GUI_MOUSE_LEFT) &&
            e->x >= b.x+12 && e->x < b.x+b.width-12 &&
            e->y >= b.y+30+first*24 && e->y < b.y+126)
            slider = (e->y-b.y-30)/24;
        if (choice != CIEL_DIALOG_WAIT) {
            dialog = 0;
            if (choice == CIEL_DIALOG_ACCEPT) {
                state = PLAYING;
                cur->game->campaign->begin(slider);
                ui.dirty = true;
                ciel_widget_flush(&ui);
                sound_start(true);
                ciel_gui_timer(ui.handle, TICK_MS);
            }
        }
    } else if (choice != CIEL_DIALOG_WAIT) {
        if (choice == CIEL_DIALOG_CANCEL) {
            music = previous_music;
            effects = previous_fx;
        } else if (dialog == VOLUME)
            muted = false;
        dialog = 0;
    } else if (dialog == VOLUME) {
        if (e->type == CIEL_GUI_MOUSE && ((e->mods | e->code)&CIEL_GUI_MOUSE_LEFT)) {
            int y = e->y-b.y;
            if (y >= 36 && y < 114) {
                slider = y >= 74;
                unsigned *gain = slider ? &effects : &music;
                *gain = bound((e->x-b.x-94)*100/(b.width-152), 0, 100);
            }
        } else if (e->type == CIEL_GUI_KEY) {
            unsigned *gain = slider ? &effects : &music;
            if (e->code == CIEL_KEY_TAB || e->code == CIEL_KEY_UP || e->code == CIEL_KEY_DOWN)
                slider ^= 1;
            if (e->code == CIEL_KEY_LEFT || e->code == CIEL_KEY_RIGHT)
                *gain = bound((int)*gain+(e->code == CIEL_KEY_LEFT ? -5 : 5), 0, 100);
        }
    }
    ui.dirty = true;
}

static void paint_dialog(ciel_canvas_t *c)
{
    ciel_box_t b = box().box;
    ciel_canvas_dialog(c, box());
    int x = b.x+14, y = b.y+38;
    unsigned ink = c->theme->foreground;
    char n[12];
    if (dialog == START) {
        const char *items[] = {cur->game->campaign->resume, "New game - Easy",
                               "New game - Normal", "New game - Hard"};
        for (int i = 0; i < 4; i++) {
            int row = b.y+30+i*24;
            if (slider == i)
                ciel_canvas_fill(c, b.x+12, row, b.width-24, 24, c->theme->accent);
            ciel_canvas_text(c, x+6, row+4, b.width-40, items[i] ? items[i] : "Choose difficulty:",
                             slider == i ? c->theme->accent_text : ink);
        }
    } else if (dialog == VOLUME) {
        for (int i = 0; i < 2; i++, y += 38) {
            int gain = i ? effects : music, width = b.width-152;
            ciel_canvas_text(c, x, y+4, 78, i ? "Effects" : "Music", ink);
            bevel(c, x+80, y+10, width, 5, c->theme->border, 0xffffff);
            int pos = x+80+gain*width/100;
            ciel_canvas_button(c, pos-5, y+2, 11, 20, "", i == slider);
            ciel_u32(n, gain);
            strcat(n, "%");
            ciel_canvas_text(c, x+width+92, y+4, 36, n, ink);
        }
    }
}

static void paint(ciel_widget_view_t *v, ciel_canvas_t *c, void *unused)
{
    (void)unused;
    int w = v->width, h = v->height, bottom = h-FOOT;
    unsigned ink = c->theme->foreground;
    if (w < 316 || h < 240) {
        ciel_canvas_text(c, 8, TOP, w-16, "Enlarge to play", ink);
        return;
    }
    int width = w-2*EDGE, height = bottom-TOP;
    if (c->ty < bottom+2) {
        bevel(c, EDGE-2, TOP-2, width+4, height+4, 0x686868, 0xffffff);
        bevel(c, EDGE-1, TOP-1, width+2, height+2, 0x282828, 0xc0c0c0);
        cur->paint(c, EDGE, TOP, width, height);
    }
    if (c->ty+c->height > bottom) {
        char value[22] = "Score: ";
        ciel_u32(value+7, score);
        const char *message = state == READY ? "Enter to start" :
            state == PAUSED ? "Paused - Enter" : state == LOST ? "Game over - F2" :
            state == WON ? "You win! - F2" : status;
        int split = w*2/5;
        bevel(c, 4, bottom+5, split-5, 20, c->theme->border, 0xffffff);
        bevel(c, split+2, bottom+5, w-split-6, 20, c->theme->border, 0xffffff);
        ciel_canvas_text(c, 10, bottom+7, split-14, value, ink);
        ciel_canvas_text(c, split+9, bottom+7, w-split-20, message, ink);
    }
    if (dialog)
        paint_dialog(c);
}

static void tick(void)
{
    if (ui.menu.open >= 0 || dialog)
        return;
    if (state == PLAYING && cur->step())
        damage(0, TOP, ui.width, ui.height-TOP);
    if (!sound_tick() && state != PLAYING)
        ciel_gui_timer(ui.handle, 0);
}

static void input(const ciel_gui_event_t *e)
{
    if (e->type == CIEL_GUI_BLUR || e->type == CIEL_GUI_RESIZE) {
        if (state == PLAYING)
            play(false);
        ciel_widget_event(&ui, e);
        ui.dirty = true;
        return;
    }
    if (ui.width < 316 || ui.height < 240)
        return;
    if (e->type == CIEL_GUI_TIMER) {
        tick();
        return;
    }
    if (dialog) {
        dialog_event(e);
        return;
    }
    bool open = ui.menu.open >= 0;
    int handled = ciel_widget_event(&ui, e);
    if (!open && ui.menu.open >= 0 && state == PLAYING) {
        clear_motion();
        sound_stop();
    }
    if (open && ui.menu.open < 0 && !dialog && state == PLAYING && !quit)
        sound_start(false);
    if (open || ui.menu.open >= 0 || (handled && e->type != CIEL_GUI_HOVER))
        return;
    if (e->type == CIEL_GUI_MOUSE || e->type == CIEL_GUI_HOVER) {
        bool press = e->type == CIEL_GUI_MOUSE && (e->code & CIEL_GUI_MOUSE_LEFT);
        if (e->x < EDGE || e->x >= (int)ui.width-EDGE ||
            e->y < TOP || e->y >= (int)ui.height-FOOT)
            return;
        if (state == PLAYING) {
            cur->pointer(e->x-EDGE, ui.width-2*EDGE, press);
            if (press)
                damage(0, ui.height-FOOT, ui.width, FOOT);
        } else if (press)
            play(false);
    } else if (e->type == CIEL_GUI_KEY || e->type == CIEL_GUI_KEY_RELEASE) {
        unsigned key = e->ch ? e->ch : e->code;
        if (key >= 'A' && key <= 'Z')
            key += 'a'-'A';
        if (e->type == CIEL_GUI_KEY_RELEASE) {
            held &= ~direction(key);
            return;
        }
        if (key == 'm') {
            muted = !muted;
            if (state == PLAYING) {
                sound_stop();
                sound_start(false);
            }
        } else if (key == 'p' || key == CIEL_KEY_ENTER || key == CIEL_KEY_F2 ||
                   (state != PLAYING && key == ' ') || (key == CIEL_KEY_ESCAPE && state == PLAYING))
            play(key == CIEL_KEY_F2);
        else if (key == CIEL_KEY_ESCAPE)
            quit = true;
        else if (state == PLAYING) {
            unsigned dir = cur->game->continuous ? direction(key) : 0;
            if (dir) {
                if (held & dir)
                    return;
                held |= dir;
            }
            cur->key(key);
        }
    }
}

int arcade_main(const arcade_app_t *app)
{
    cur = app;
    st.continuous = app->game->continuous;
    ciel_system_info_t info;
    seed = !ciel_sysinfo(&info) ? info.uptime_ms | 1u : 1;
    if (!ciel_path(CIEL_APP_CONFIG, "arcade", config, sizeof(config)))
        preferences(false);
    if (ciel_widget_open(&ui, cur->game->name, cur->game->width+2*EDGE+4, cur->game->height+TOP+FOOT+24) < 0)
        return 1;
    ui.on_paint = paint;
    ui.on_action = action;
    level = 1;
    cur->reset();
    sound_init();
    if (cur->game->campaign)
        play(false);
    ciel_widget_menus(&ui, menus, 3);
    if (cur->game->continuous)
        ciel_ioctl(0, CIEL_IOCTL_WINDOW_KEY_EDGES, ui.handle);
    if (cur->game->pointer)
        ciel_gui_hover(ui.handle, CIEL_GUI_SURFACE_MAX_HEIGHT);
    while (!quit) {
        games[1].disabled = state != PLAYING && state != PAUSED;
        games[1].label = state == PAUSED ? "Resume       P" : "Pause        P";
        options[0].checked = music != 0;
        options[1].checked = effects != 0;
        options[2].checked = muted;
        ciel_gui_event_t e;
        if (ciel_widget_pump(&ui, &e) != 1 || e.type == CIEL_GUI_CLOSE)
            break;
        unsigned before = state, previous = score;
        bool modal = dialog != 0;
        input(&e);
        if (modal && !dialog && state == PLAYING)
            sound_start(false);
        if (previous != score) {
            if (best < score)
                best = score;
            damage(0, ui.height-FOOT, ui.width, FOOT);
        }
        if (before == PLAYING && (state == LOST || state == WON)) {
            sound_finish(state == WON);
            ui.dirty = true;
            preferences(true);
        }
    }
    sound_stop();
    if (cur->game->campaign && (state == PLAYING || state == PAUSED))
        cur->game->campaign->save();
    if (dialog == VOLUME) {
        music = previous_music;
        effects = previous_fx;
    }
    preferences(true);
    ciel_widget_close(&ui);
    return 0;
}
