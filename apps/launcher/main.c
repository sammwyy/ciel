#include <ciel/string.h>
#include <ciel/widgets.h>

enum { MAX_RESULTS = 32, HISTORY = 8, ROW = 24, TOP = 88,
       RUN_W = 392, RUN_H_MIN = 76, RUN_TOP = 68, RUN_MAX_VIS = 6 };
typedef struct {
    char value[CIEL_PATH_MAX], icon[CIEL_ICON_KEY_MAX], name[CIEL_NAME_MAX];
} result_t;

static ciel_widget_view_t ui;
static result_t results[MAX_RESULTS];
static char query[CIEL_PATH_MAX], history[HISTORY][CIEL_PATH_MAX], history_path[CIEL_PATH_MAX];
static char folder[CIEL_PATH_MAX];
static int dirs[CIEL_FDS - 4], depth, root, count, selected, first, visible;
static bool run, searching, replace, partial, pending_open, dropdown_open;
static const char *error;
static const char *roots[] = {"/apps", NULL, NULL, "/shared", "/system/docs", "/volumes"};
static const char *commands[] = {
#define LOCAL(cmd, ...) #cmd,
#define NET(cmd, ...) #cmd,
#include "../../system/commands.def"
#undef NET
#undef LOCAL
    "settings", "edit", "play", "view", "help"
};

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

/* Inline calculator for expressions prefixed with '=' (e.g. "= 25*4", "= (10+2)/3").
 * Uses 1e4 scaled 64-bit fixed-point arithmetic (zero float library overhead). */
enum { CALC_SCALE = 10000 };
typedef struct {
    const char *p;
    bool ok;
} calc_ctx_t;

static void calc_ws(calc_ctx_t *c)
{
    while (*c->p == ' ' || *c->p == '\t')
        c->p++;
}

static int64_t calc_expr(calc_ctx_t *c);

static int64_t calc_factor(calc_ctx_t *c)
{
    calc_ws(c);
    if (*c->p == '+') { c->p++; return calc_factor(c); }
    if (*c->p == '-') { c->p++; return -calc_factor(c); }
    if (*c->p == '(') {
        c->p++;
        int64_t v = calc_expr(c);
        calc_ws(c);
        if (*c->p == ')') c->p++;
        else c->ok = false;
        return v;
    }
    if (!(*c->p >= '0' && *c->p <= '9') && *c->p != '.') {
        c->ok = false;
        return 0;
    }
    int64_t whole = 0, frac = 0, fdiv = 1;
    while (*c->p >= '0' && *c->p <= '9') {
        whole = whole * 10 + (*c->p++ - '0');
        if (whole > 100000000000LL) { c->ok = false; return 0; }
    }
    if (*c->p == '.') {
        c->p++;
        while (*c->p >= '0' && *c->p <= '9') {
            if (fdiv < CALC_SCALE) {
                frac = frac * 10 + (*c->p - '0');
                fdiv *= 10;
            }
            c->p++;
        }
    }
    return whole * CALC_SCALE + frac * (CALC_SCALE / fdiv);
}

static int64_t calc_term(calc_ctx_t *c)
{
    int64_t v = calc_factor(c);
    for (;;) {
        calc_ws(c);
        char op = *c->p;
        if (op != '*' && op != '/' && op != '%')
            break;
        c->p++;
        int64_t r = calc_factor(c);
        if (op == '*')
            v = (v * r) / CALC_SCALE;
        else if (r == 0) {
            c->ok = false;
            return 0;
        } else if (op == '/')
            v = (v * CALC_SCALE) / r;
        else
            v = ((v / CALC_SCALE) % (r / CALC_SCALE ? r / CALC_SCALE : 1)) * CALC_SCALE;
    }
    return v;
}

static int64_t calc_expr(calc_ctx_t *c)
{
    int64_t v = calc_term(c);
    for (;;) {
        calc_ws(c);
        char op = *c->p;
        if (op != '+' && op != '-')
            break;
        c->p++;
        int64_t r = calc_term(c);
        v = op == '+' ? v + r : v - r;
    }
    return v;
}

static bool eval_calc(const char *input, char out[64])
{
    if (!input || input[0] != '=')
        return false;
    calc_ctx_t c = {.p = input + 1, .ok = true};
    calc_ws(&c);
    if (!*c.p)
        return false;
    int64_t v = calc_expr(&c);
    calc_ws(&c);
    if (!c.ok || *c.p)
        return false;
    bool neg = v < 0;
    uint64_t av = neg ? (uint64_t)(-v) : (uint64_t)v;
    uint64_t whole = av / CALC_SCALE;
    unsigned frac = (unsigned)(av % CALC_SCALE);
    char buf[32];
    int n = 0;
    if (whole == 0)
        buf[n++] = '0';
    else {
        char rev[24];
        int rn = 0;
        while (whole && rn < 23) {
            rev[rn++] = (char)('0' + (whole % 10));
            whole /= 10;
        }
        while (rn)
            buf[n++] = rev[--rn];
    }
    buf[n] = '\0';
    size_t o = 0;
    if (neg) out[o++] = '-';
    o += ciel_strlcpy(out + o, buf, 64 - o);
    if (frac) {
        char fbuf[5] = {
            (char)('0' + (frac / 1000) % 10),
            (char)('0' + (frac / 100) % 10),
            (char)('0' + (frac / 10) % 10),
            (char)('0' + frac % 10),
            '\0'
        };
        int fl = 4;
        while (fl > 0 && fbuf[fl - 1] == '0')
            fbuf[--fl] = '\0';
        if (fl > 0 && o + 1 < 64) {
            out[o++] = '.';
            ciel_strlcpy(out + o, fbuf, 64 - o);
        }
    }
    return true;
}

static bool prefix(const char *s, const char *part)
{
    while (*part)
        if (lower(*s++) != lower(*part++))
            return false;
    return true;
}

static bool matches(const char *s)
{
    do {
        if (prefix(s, query))
            return true;
    } while (!run && *s++);
    return false;
}

static void add(const char *value, const char *name, const char *icon)
{
    if (count >= MAX_RESULTS)
        return;
    for (int i = 0; i < count; i++)
        if (!strcmp(value, results[i].value))
            return;
    result_t *r = results + count++;
    ciel_strlcpy(r->value, value, sizeof(r->value));
    ciel_strlcpy(r->name, name, sizeof(r->name));
    ciel_strlcpy(r->icon, icon, sizeof(r->icon));
}

static void stop(void)
{
    while (depth)
        ciel_close(dirs[--depth]);
    if (searching)
        ciel_gui_timer(ui.handle, 0);
    searching = false;
}

static void descend(const char *path)
{
    if (depth == (int)(sizeof(dirs) / sizeof(*dirs))) {
        partial = true;
        return;
    }
    int fd = ciel_opendir(path);
    if (fd >= 0) {
        dirs[depth++] = fd;
        ciel_strlcpy(folder, path, sizeof(folder));
    }
}

/* Keep only open ancestors, and yield between small directory batches. */
static void scan(void)
{
    for (int work = 0; work < 16 && count < MAX_RESULTS; work++) {
        if (!depth) {
            if (root == (run ? 2 : 6)) {
                stop();
                return;
            }
            descend(roots[root++]);
            continue;
        }
        ciel_dirent_t e;
        int n = ciel_readdir(dirs[depth - 1], &e);
        if (n != 1) {
            partial |= n < 0;
            ciel_close(dirs[--depth]);
            unsigned len = strlen(folder);
            while (len && folder[len - 1] != '/')
                len--;
            folder[len > 1 ? len - 1 : 1] = 0;
            continue;
        }
        char path[CIEL_PATH_MAX];
        if (e.name[0] == '.' || ciel_path_join(folder, e.name, path, sizeof(path)))
            continue;
        bool dir = e.type == CIEL_DIRENT_DIR;
        if (root <= 2) {
            ciel_app_info_t app;
            if (dir && !ciel_app_info(path, &app) && app.graphical &&
                (matches(app.name) || matches(app.id) || matches(e.name)))
                add(path, app.name, app.icon);
        } else {
            if (matches(e.name))
                add(path, e.name, dir ? "folder" : "file");
            if (dir)
                descend(path);
        }
    }
    if (count == MAX_RESULTS) {
        partial = true;
        stop();
    }
}

static void search(void)
{
    stop();
    error = NULL;
    partial = pending_open = false;
    first = count = root = 0;
    selected = -1;
    if (query[0] == '=') {
        char ans[64];
        if (eval_calc(query, ans)) {
            char label[80];
            size_t o = ciel_strlcpy(label, "= ", sizeof(label));
            ciel_strlcpy(label + o, ans, sizeof(label) - o);
            add(ans, label, "calculator");
            selected = 0;
        }
        return;
    }
    if (run) {
        for (int i = 0; i < HISTORY; i++)
            if (*history[i] && matches(history[i]))
                add(history[i], "", "clock");
        if (*query)
            for (unsigned i = 0; i < sizeof(commands) / sizeof(*commands); i++)
                if (matches(commands[i]))
                    add(commands[i], "", "terminal");
    }
    if (!*query)
        return;
    searching = true;
    ciel_gui_timer(ui.handle, 40);
    scan();
}

static void remember(void)
{
    if (!*history_path || query[0] == ' ')
        return;
    int n = 0;
    while (n < HISTORY - 1 && *history[n] && strcmp(history[n], query))
        n++;
    memmove(history + 1, history, n * sizeof(query));
    memset(history[0], 0, sizeof(query));
    ciel_strlcpy(history[0], query, sizeof(query));
    int fd = ciel_open(history_path);
    ciel_replace_file(history_path, fd == CIEL_ERR_NOT_FOUND ? -1 : fd, history, sizeof(history));
    if (fd >= 0)
        ciel_close(fd);
}

/* A simple GUI command (e.g. "settings display") should not leave a
 * Terminal behind. Resolve it through the same registry as the shell. */
static int command(void)
{
    char name[CIEL_NAME_MAX], image[CIEL_PATH_MAX];
    unsigned n = 0;
    while (query[n] && query[n] != ' ' && n < sizeof(name) - 1)
        n++;
    memcpy(name, query, n);
    name[n] = 0;
    const char *arg = query + n;
    while (*arg == ' ')
        arg++;
    bool simple = !query[n] || query[n] == ' ';
    for (const char *p = arg; simple && *p; p++)
        simple = (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
                 (*p >= '0' && *p <= '9') || *p == '_' || *p == '-' || *p == '/' || *p == '.';
    if (simple && !ciel_command_resolve(name, image, sizeof(image))) {
        unsigned len = strlen(image);
        if (len > 9 && !strcmp(image + len - 9, "/main.elf")) {
            image[len - 9] = 0;
            ciel_app_info_t app;
            if (!ciel_app_info(image, &app) && app.graphical) {
                const char *args[] = {name, arg};
                return ciel_spawn(name, *arg ? 2 : 1, args);
            }
        }
    }
    const char *args[] = {"terminal", "-e", query};
    return ciel_spawn("/apps/terminal.app/main.elf", 3, args);
}

static int launch(void)
{
    if (query[0] == '=') {
        char ans[64];
        if (eval_calc(query, ans)) {
            ciel_clipboard_set(ans, strlen(ans), CIEL_CLIPBOARD_TEXT);
            return 0;
        }
        return CIEL_ERR_INVALID;
    }
    if (selected >= 0)
        ciel_strlcpy(query, results[selected].value, sizeof(query));
    char path[CIEL_PATH_MAX];
    ciel_dirent_t file;
    const char *text = query;
    if (text[0] == '~' && (text[1] == '/' || !text[1]))
        text += text[1] ? 2 : 1;
    if (!ciel_path_join(ciel_get_home(), text, path, sizeof(path)) && ciel_stat(path, &file) == 1) {
        unsigned len = strlen(path);
        if (file.type == CIEL_DIRENT_DIR || len < 4 || strcmp(path + len - 4, ".elf"))
            return ciel_open_file(path);
    }
    if (!run)
        return CIEL_APP_IO;
    if (selected < 0)
        for (int i = 0; i < count; i++)
            if (*results[i].name && strlen(query) == strlen(results[i].name) &&
                prefix(results[i].name, query))
                return ciel_open_file(results[i].value);
    ciel_app_info_t app;
    if (!ciel_app_info(query, &app))
        return ciel_app_launch(app.id, NULL);
    return command();
}

static void sync_run_height(void)
{
    if (!run)
        return;
    int shown = dropdown_open && count > 0 ? (count < RUN_MAX_VIS ? count : RUN_MAX_VIS) : 0;
    visible = shown;
    unsigned target = shown ? (unsigned)(RUN_TOP + shown * ROW + 10) : RUN_H_MIN;
    if (ui.height != target) {
        ciel_gui_resize(ui.handle, RUN_W, target);
        ui.width = RUN_W;
        ui.height = target;
    }
}

static void draw_dropdown_arrow(ciel_canvas_t *c, int cx, int cy, bool up, uint32_t color)
{
    for (int i = 0; i < 4; i++)
        ciel_canvas_fill(c, cx - 3 + i, cy + (up ? 3 - i : i), 7 - 2 * i, 1, color);
}

static void paint(ciel_widget_view_t *v, ciel_canvas_t *c, void *ctx)
{
    (void)ctx;
    int w = v->width, h = v->height;
    const ciel_gui_theme_t *t = c->theme;
    if (run) {
        ciel_canvas_fill(c, 0, 0, w, h, t->panel);
        ciel_canvas_frame(c, 0, 0, w, h, t->border);
        ciel_canvas_fill(c, 1, 1, w - 2, 2, t->accent);
        ciel_canvas_icon(c, "terminal", 12, 10, 16);
        ciel_canvas_text(c, 34, 10, 60, "Run", t->foreground);
        const char *top_hint = error ? error :
                               selected >= 0 && dropdown_open ? results[selected].value :
                               "Command, app, path, or = 2+2";
        ciel_canvas_text(c, 84, 10, w - 96, top_hint, error ? t->danger : t->muted);

        int ix = 12, iy = 34, iw = w - 96, ih = 28;
        int aw = 24;
        ciel_canvas_fill(c, ix, iy, iw, ih, t->surface);
        ciel_canvas_frame(c, ix, iy, iw, ih, t->accent);
        int text_w = iw - aw - 12;
        int len = strlen(query), cols = text_w > 16 ? text_w / 8 : 1;
        const char *shown = query + (len > cols ? len - cols : 0);
        int pixels = (int)font_measure(c->font, shown, 256);
        if (pixels > text_w)
            pixels = text_w;
        if (replace)
            ciel_canvas_fill(c, ix + 6, iy + 5, pixels, 18, t->selection);
        else
            ciel_canvas_fill(c, ix + 7 + pixels, iy + 5, 1, 18, t->foreground);
        ciel_canvas_text(c, ix + 6, iy + 6, text_w, shown, replace ? t->accent_text : t->foreground);

        /* Dropdown arrow button attached to right edge of input */
        int ax = ix + iw - aw;
        ciel_canvas_fill(c, ax, iy + 1, 1, ih - 2, t->border);
        ciel_canvas_gradient(c, ax + 1, iy + 1, aw - 2, ih - 2,
                             dropdown_open ? t->panel : t->panel_light, t->panel);
        draw_dropdown_arrow(c, ax + aw / 2, iy + 12, dropdown_open,
                            count ? t->foreground : t->muted);

        ciel_canvas_button(c, w - 76, iy, 64, ih, "Run", true);

        if (dropdown_open && visible > 0) {
            int lh = visible * ROW + 2;
            ciel_canvas_fill(c, ix, RUN_TOP, w - 24, lh, t->surface);
            ciel_canvas_frame(c, ix, RUN_TOP, w - 24, lh, t->border);
            for (int i = first; i < count && i < first + visible; i++) {
                int y = RUN_TOP + 1 + (i - first) * ROW;
                result_t *r = results + i;
                if (i == selected)
                    ciel_canvas_selection(c, (ciel_box_t){ix + 1, y, w - 26, ROW});
                ciel_canvas_icon(c, r->icon, ix + 8, y + 4, 16);
                ciel_canvas_text(c, ix + 30, y + 4, w - 62, *r->name ? r->name : r->value,
                                 i == selected ? t->accent_text : t->foreground);
            }
        }
        return;
    }

    ciel_canvas_fill(c, 0, 0, w, h, t->panel);
    ciel_canvas_icon(c, "search", 14, 9, 32);
    ciel_canvas_text(c, 57, 18, w - 70,
                     "Search apps, files, or type = 2+2 to calculate.", t->foreground);
    ciel_canvas_fill(c, 14, 49, w - 28, 28, t->surface);
    ciel_canvas_frame(c, 14, 49, w - 28, 28, t->accent);
    int len = strlen(query), cols = (w - 48) / 8;
    const char *shown = query + (len > cols ? len - cols : 0);
    int pixels = (int)font_measure(c->font, shown, 256);
    if (replace)
        ciel_canvas_fill(c, 20, 54, pixels, 18, t->selection);
    else
        ciel_canvas_fill(c, 21 + pixels, 54, 1, 18, t->foreground);
    ciel_canvas_text(c, 20, 55, w - 42, shown, replace ? t->accent_text : t->foreground);
    ciel_canvas_fill(c, 14, TOP, w - 28, visible * ROW + 2, t->surface);
    ciel_canvas_frame(c, 14, TOP, w - 28, visible * ROW + 2, t->border);
    for (int i = first; i < count && i < first + visible; i++) {
        int y = TOP + 1 + (i - first) * ROW;
        result_t *r = results + i;
        if (i == selected)
            ciel_canvas_selection(c, (ciel_box_t){15, y, w - 30, ROW});
        ciel_canvas_icon(c, r->icon, 22, y + 4, 16);
        ciel_canvas_text(c, 46, y + 4, w - 66, *r->name ? r->name : r->value,
                         i == selected ? t->accent_text : t->foreground);
    }
    const char *hint = error ? error : selected >= 0 ? results[selected].value :
                       searching ? "Searching..." : partial ? "Partial results. Refine your search." :
                       count ? "Arrows to select, Tab to complete" : *query ? "No matches" :
                       "Start typing to search.";
    ciel_canvas_text(c, 14, h - 65, w - 28, hint, error ? t->danger : t->muted);
    ciel_canvas_button(c, w - 184, h - 39, 80, 28, "Open", true);
    ciel_canvas_button(c, w - 94, h - 39, 80, 28, "Cancel", false);
}

static bool handle(ciel_gui_event_t e)
{
    bool submit = false;
    if (e.type == CIEL_GUI_CLOSE || (run && e.type == CIEL_GUI_BLUR))
        return false;
    if (e.type == CIEL_GUI_TIMER && searching) {
        scan();
        submit = pending_open;
    } else if (e.type == CIEL_GUI_MOUSE && (e.code & CIEL_GUI_MOUSE_LEFT)) {
        int x = e.x, y = e.y, w = ui.width, h = ui.height;
        if (run) {
            int ix = 12, iy = 34, iw = w - 96, aw = 24;
            if (y >= iy && y < iy + 28) {
                if (x >= w - 76 && x < w - 12)
                    submit = true;
                else if (x >= ix + iw - aw && x < ix + iw) {
                    dropdown_open = !dropdown_open;
                    if (!dropdown_open)
                        selected = -1;
                    sync_run_height();
                } else if (x >= ix && x < ix + iw - aw) {
                    selected = -1;
                }
            } else if (dropdown_open && visible > 0 &&
                       x >= ix && x < w - 12 && y > RUN_TOP && y <= RUN_TOP + visible * ROW) {
                int i = first + (y - RUN_TOP - 1) / ROW;
                if (i < count) {
                    ciel_strlcpy(query, results[i].value, sizeof(query));
                    selected = i;
                    submit = true;
                }
            }
        } else {
            if (y >= h - 39 && y < h - 11) {
                if (x >= w - 94 && x < w - 14)
                    return false;
                submit = x >= w - 184 && x < w - 104;
            } else if (x >= 14 && x < w - 14 && y > TOP && y <= TOP + visible * ROW) {
                int i = first + (y - TOP - 1) / ROW;
                if (i < count) {
                    submit = i == selected;
                    selected = i;
                }
            } else if (y >= 49 && y < 77)
                selected = -1;
        }
    } else if (e.type == CIEL_GUI_MOUSE && e.ch) {
        if (!run || dropdown_open) {
            int offset = first - (int)e.ch;
            first = count <= visible || offset < 0 ? 0 : offset > count - visible ? count - visible : offset;
            selected = -1;
        }
    } else if (e.type == CIEL_GUI_KEY) {
        int n = strlen(query);
        if (e.code == CIEL_KEY_ESCAPE) {
            if (run && dropdown_open) {
                dropdown_open = false;
                selected = -1;
                sync_run_height();
                ui.dirty = true;
                return true;
            }
            return false;
        }
        if (e.code == CIEL_KEY_ENTER)
            submit = true;
        else if (e.code == CIEL_KEY_DOWN || e.code == CIEL_KEY_UP) {
            if (count) {
                if (run && !dropdown_open) {
                    dropdown_open = true;
                    sync_run_height();
                }
                selected = e.code == CIEL_KEY_DOWN ? (selected + 1) % count :
                           selected <= 0 ? count - 1 : selected - 1;
                if (selected < first)
                    first = selected;
                if (visible > 0 && selected >= first + visible)
                    first = selected - visible + 1;
            }
        } else if (e.code == CIEL_KEY_TAB && count) {
            ciel_strlcpy(query, results[selected < 0 ? 0 : selected].value, sizeof(query));
            replace = false;
            search();
            sync_run_height();
        } else if (e.mods & CIEL_MOD_CTRL) {
            if (e.ch == 'a' || e.ch == 'A')
                replace = true;
        } else if (e.code == CIEL_KEY_BACKSPACE || (e.ch >= 32 && e.ch <= 126)) {
            if (replace)
                n = 0;
            replace = false;
            if (e.code == CIEL_KEY_BACKSPACE) {
                if (n)
                    n--;
            } else if (n < CIEL_PATH_MAX - 1)
                query[n++] = e.ch;
            query[n] = 0;
            search();
            if (run) {
                dropdown_open = *query && count > 0;
                sync_run_height();
            }
        }
    } else
        return true;
    if (submit && (selected >= 0 || *query)) {
        if (searching && !count && !run) {
            pending_open = true;
            ui.dirty = true;
            return true;
        }
        pending_open = false;
        if (!run && selected < 0 && count)
            selected = 0;
        int result = launch();
        if (result >= 0) {
            if (run)
                remember();
            return false;
        }
        error = ciel_launch_message(result);
    }
    ui.dirty = true;
    return true;
}

int main(int argc, char **argv)
{
    run = argc == 2 && !strcmp(argv[1], "run");
    char personal[CIEL_PATH_MAX];
    if (ciel_path(CIEL_PATH_USER_APPS, NULL, personal, sizeof(personal)))
        return 1;
    roots[1] = personal;
    roots[2] = ciel_get_home();
    if (run && !ciel_path(CIEL_APP_CONFIG, "history", history_path, sizeof(history_path))) {
        int fd = ciel_open(history_path);
        if (fd >= 0) {
            unsigned used = 0;
            while (used < sizeof(history)) {
                int n = ciel_read(fd, (char *)history + used, sizeof(history) - used);
                if (n <= 0) {
                    memset(history, 0, sizeof(history));
                    break;
                }
                used += n;
            }
            ciel_close(fd);
            for (int i = 0; i < HISTORY; i++)
                history[i][CIEL_PATH_MAX - 1] = 0;
        }
    }
    if (ciel_widget_open(&ui, run ? "Run" : "Find",
                          run ? RUN_W : 456, run ? RUN_H_MIN : 384) < 0)
        return 1;
    if (run) {
        ciel_system_info_t info;
        int px = 120, py = 140;
        if (ciel_sysinfo(&info) == 0 && info.screen_width > RUN_W) {
            px = ((int)info.screen_width - RUN_W) / 2;
            py = (int)info.screen_height / 3;
            if (py < 40) py = 40;
        }
        ciel_gui_set_type(ui.handle, CIEL_WIN_POPUP, px, py);
        visible = 0;
    } else {
        ciel_ioctl(0, CIEL_IOCTL_WINDOW_DIALOG, (unsigned)(uintptr_t)"search");
        visible = ((int)ui.height - TOP - 74) / ROW;
    }
    ui.on_paint = paint;
    search();
    ciel_gui_event_t event;
    while (ciel_widget_pump(&ui, &event) == 1 && handle(event))
        ;
    stop();
    ciel_widget_close(&ui);
    return 0;
}
