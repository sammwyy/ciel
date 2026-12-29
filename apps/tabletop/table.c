#include "table.h"

enum { NEW = 1, REPLAY, UNDO, QUIT, RULES, SOUND, MOTION, VARIANT = 20, HISTORY = 32 };
position_t pos;
int mode, option, selected = -1, offset;
const char *message;
static position_t history[HISTORY];
static unsigned cursor, depth, seed, deal;
static ciel_widget_view_t ui;
static bool quit, help;
static int origin_x, origin_y;
static bool sound_on = true, animate = true, ticking;
static enum effect pending_effect;
static int duration;
int frames_left;

#define ITEM(s,n) {.label=(s), .action=(n)}
static ciel_menu_item_t actions[] = {
    ITEM("New game    F2", NEW), ITEM("Restart     R", REPLAY),
    ITEM("Undo        U", UNDO), ITEM("Exit", QUIT)
};
static ciel_menu_item_t variants[] = {
    ITEM("Sound       M", SOUND), ITEM("Animations", MOTION),
    ITEM(NULL, VARIANT), ITEM(NULL, VARIANT+1), ITEM(NULL, VARIANT+2)
};
static const ciel_menu_item_t info[] = {ITEM("How to play", RULES)};
static ciel_menu_t menus[] = {
    CIEL_MENU("Game", actions), CIEL_MENU("Options", variants), CIEL_MENU("Help", info)
};

/* The model commits first. A new action can replace the visual transition
 * without delaying a move or leaving a half-updated board. */
void feedback(enum effect effect, int frames)
{
    pending_effect = effect;
    frames_left = duration = animate ? frames : 0;
}

int slide(int from, int to)
{
    if (!frames_left)
        return to;
    return to+(from-to)*frames_left*frames_left/(duration*duration);
}

static void effects(bool advance)
{
    if (pending_effect && sound_on)
        play_effect(pending_effect);
    pending_effect = SILENCE;
    if (advance && frames_left) {
        frames_left--;
        ciel_widget_invalidate(&ui, origin_x, origin_y, TW, TH);
    }
    bool active = stream_effects() || frames_left;
    if (ticking != active) {
        ciel_gui_timer(ui.handle, active ? 25 : 0);
        ticking = active;
    }
}

unsigned random_below(unsigned n)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed%n;
}

void shuffle(uint8_t *a, int n)
{
    while (n > 1) {
        unsigned k = random_below(n);
        uint8_t tmp = a[--n];
        a[n] = a[k];
        a[k] = tmp;
    }
}

void remember(void)
{
    if (mode != MINES) {
        history[cursor] = pos;
        cursor = (cursor+1)%HISTORY;
        if (depth < HISTORY)
            depth++;
    }
    pos.moves++;
    selected = -1;
    message = NULL;
}

static void reset(void)
{
    depth = cursor = 0;
    selected = -1;
    offset = 0;
    message = NULL;
    help = false;
    memset(&pos, 0, sizeof(pos));
    seed = deal;
    feedback(SILENCE, 0);
    board.init();
}

void start(int variant)
{
    option = variant;
    seed = deal;
    random_below(2);
    deal = seed;
    reset();
}

static void action(ciel_widget_view_t *v, unsigned id, void *unused)
{
    (void)unused;
    if (id >= VARIANT)
        start(id-VARIANT);
    else if (id == NEW)
        start(option);
    else if (id == REPLAY)
        reset();
    else if (id == UNDO && depth) {
        cursor = (cursor+HISTORY-1)%HISTORY;
        pos = history[cursor];
        depth--;
        selected = -1;
        offset = mode == TILES ? -1 : 0;
        message = NULL;
        feedback(BACK, 0);
    } else if (id == SOUND) {
        sound_on = !sound_on;
        if (sound_on)
            feedback(PICK_UP, 0);
    } else if (id == MOTION) {
        animate = !animate;
        frames_left = 0;
    } else if (id == QUIT)
        quit = true;
    else if (id == RULES)
        help = true;
    v->dirty = true;
}

void label(canvas_t *c, int x, int y, const char *text, unsigned color)
{
    ciel_canvas_text(c, x, y, strlen(text)*8, text, color);
}

void number(canvas_t *c, int x, int y, int n, unsigned color)
{
    char text[11];
    ciel_u32(text, magnitude(n));
    if (n < 0)
        label(c, x-8, y, "-", color);
    label(c, x, y, text, color);
}

void relief(canvas_t *c, int x, int y, int w, int h, unsigned light, unsigned dark)
{
    ciel_canvas_fill(c, x, y, w, 1, light);
    ciel_canvas_fill(c, x, y, 1, h, light);
    ciel_canvas_fill(c, x, y+h-1, w, 1, dark);
    ciel_canvas_fill(c, x+w-1, y, 1, h, dark);
}

void dot(canvas_t *c, int x, int y, int r, unsigned color)
{
    for (int j = -r, d = 0; j <= r; j++) {
        while ((d+1)*(d+1)+j*j <= r*r)
            d++;
        while (d*d+j*j > r*r)
            d--;
        ciel_canvas_fill(c, x-d, y+j, d*2+1, 1, color);
    }
}

static ciel_dialog_t instructions(void)
{
    return (ciel_dialog_t){{origin_x+80, origin_y+104, 448, 166}, board.name, NULL, "Close"};
}

static void paint(ciel_widget_view_t *v, canvas_t *canvas, void *unused)
{
    (void)unused;
    int w = v->width, h = v->height;
    if (w < TW || h < TH+48) {
        label(canvas, 12, 40, "Enlarge the window to play", canvas->theme->foreground);
        return;
    }
    origin_x = (w-TW)/2;
    origin_y = (h-TH)/2;
    ciel_canvas_fill(canvas, 0, 24, w, h-48, mode == BOXES ? 0x252939 : FELT);
    canvas_t area = *canvas;
    area.tx -= origin_x;
    area.ty -= origin_y;
    if (visible(&area, 0, 0, TW, TH))
        board.draw(&area);
    unsigned ink = canvas->theme->foreground;
    relief(canvas, 3, h-22, 100, 20, canvas->theme->border, 0xffffff);
    label(canvas, 9, h-20, board.name, ink);
    const char *s = pos.result ? pos.result : message ? message : board.tip;
    ciel_canvas_text(canvas, 112, h-20, w-117, s, ink);
    if (help) {
        ciel_dialog_t d = instructions();
        ciel_canvas_dialog(canvas, d);
        for (int i = 0; i < 3; i++)
            label(canvas, d.box.x+14, d.box.y+39+22*i, board.rules[i], ink);
    }
}

static void key(unsigned k)
{
    if (k == CIEL_KEY_ESCAPE) {
        selected = -1;
        offset = mode == TILES ? -1 : 0;
        message = NULL;
    } else if (k == CIEL_KEY_F2 || k == 'r' || k == 'u')
        action(&ui, k == 'u' ? UNDO : k == 'r' ? REPLAY : NEW, NULL);
    else if (k == 'm')
        action(&ui, SOUND, NULL);
    else if (board.key)
        board.key(k);
}

static void click(int x, int y, bool right)
{
    if (!pos.result && inside(x, y, 0, 0, TW, TH))
        board.click(x, y, right);
}

int main(void)
{
    ciel_system_info_t system;
    deal = !ciel_sysinfo(&system) ? system.uptime_ms | 1u : 1;
    mode = board.kind;
    start(0);
    if (ciel_widget_open(&ui, board.name, TW+4, TH+72) < 0)
        return 1;
    ui.on_paint = paint;
    ui.on_action = action;
    if (board.options[0]) {
        for (int i = 0; i < 3; i++)
            variants[i+2].label = board.options[i];
    } else
        menus[1].count = 2;
    ciel_widget_menus(&ui, menus, 3);
    int drag_x = 0, drag_y = 0;
    bool tracking = false;
    while (!quit) {
        if (!sound_on)
            quiet();
        variants[0].checked = sound_on;
        variants[1].checked = animate;
        for (int i = 0; i < 3; i++)
            variants[i+2].checked = i == option;
        actions[2].disabled = !depth;
        ciel_gui_event_t e;
        if (ciel_widget_flush(&ui))
            break;
        if (pending_effect)
            effects(false);
        if (ciel_widget_read(&ui, &e) != 1 || e.type == CIEL_GUI_CLOSE)
            break;
        if (e.type == CIEL_GUI_TIMER) {
            effects(true);
            continue;
        }
        if (e.type == CIEL_GUI_BLUR) {
            quiet();
            frames_left = 0;
            ui.dirty = true;
        }
        if (e.type == CIEL_GUI_BLUR || e.type == CIEL_GUI_RESIZE)
            tracking = false;
        if (help && e.type != CIEL_GUI_RESIZE) {
            if (ciel_dialog_event(instructions(), &e) != CIEL_DIALOG_WAIT) {
                help = false;
                ui.dirty = true;
            }
            continue;
        }
        if (ciel_widget_event(&ui, &e) || ui.menu.open >= 0)
            continue;
        if (ui.width < TW || ui.height < TH+48)
            continue;
        if (e.type == CIEL_GUI_KEY) {
            tracking = false;
            key(e.ch ? e.ch : e.code);
        } else if (e.type == CIEL_GUI_MOUSE) {
            int x = e.x-origin_x, y = e.y-origin_y;
            if (e.code) {
                click(x, y, e.code & CIEL_GUI_MOUSE_RIGHT);
                drag_x = x;
                drag_y = y;
                tracking = mode >= KLONDIKE && mode <= CHESS && selected >= 0 &&
                           (e.code & CIEL_GUI_MOUSE_LEFT);
            } else if (tracking && (e.mods & (CIEL_GUI_MOUSE_LEFT<<8))) {
                tracking = false;
                if (magnitude(x-drag_x)+magnitude(y-drag_y) > 8)
                    click(x, y, false);
            } else
                continue;
        } else
            continue;
        ui.dirty = true;
    }
    quiet();
    ciel_widget_close(&ui);
    return 0;
}
