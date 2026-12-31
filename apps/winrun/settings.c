#include <ciel/runner.h>
#include <ciel/widgets.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "settings.h"

#define DISABLED "PE32 (Windows) executables are disabled on this system"
enum { GENERAL, RULES, DLLS, PAGES };
enum { SAVE = 1, CANCEL, ENABLE, EXTENSIONS, MAGIC, BRIDGES, REFRESH, DEFAULTS };

typedef struct {
    char name[CIEL_NAME_MAX], file[CIEL_NAME_MAX];
    bool bundled;
} bridge_t;

typedef struct {
    ciel_runner_t rule, saved;
    unsigned count;
    bridge_t *dlls;
    int page, edges[PAGES + 1], list;
    ciel_box_t tabs;
    const char *notice;
    bool done;
} settings_t;

/* Enumerate installed candidates without running third-party initializers. */
static void discover(settings_t *s, const char *path, bool bundled)
{
    int dir = ciel_opendir(path);
    if (dir < 0)
        return;
    ciel_dirent_t file;
    while (ciel_readdir(dir, &file) == 1) {
        const char *dot = strchr(file.name, '.');
        if (file.type != CIEL_DIRENT_FILE || strncmp(file.name, "lib", 3) ||
            !dot || dot <= file.name + 3 || (strcmp(dot, ".so.1") && strcmp(dot, ".so")))
            continue;
        char name[CIEL_NAME_MAX];
        unsigned len = dot - file.name - 3;
        unsigned i = 0;
        for (; i < len; i++) {
            char ch = file.name[i+3];
            if (!islower(ch) && !isdigit(ch) && ch != '-' && ch != '_')
                break;
            name[i] = ch;
        }
        if (i != len || len + sizeof("win/lib.so.1") > CIEL_NAME_MAX)
            continue;
        strcpy(name + len, ".dll");
        for (i = 0; i < s->count && strcmp(s->dlls[i].name, name); i++)
            ;
        if (i < s->count) {
            /* WinRun tries the versioned name across all roots first. */
            if (!strcmp(dot, ".so.1") && !strstr(s->dlls[i].file, ".so.1")) {
                strcpy(s->dlls[i].file, file.name);
                s->dlls[i].bundled = bundled;
            }
            continue;
        }
        void *list = realloc(s->dlls, (s->count + 1) * sizeof(*s->dlls));
        if (!list)
            break;
        s->dlls = list;
        strcpy(s->dlls[i].name, name);
        strcpy(s->dlls[i].file, file.name);
        s->dlls[i].bundled = bundled;
        s->count++;
    }
    ciel_close(dir);
}

static void libraries(settings_t *s)
{
    s->count = 0;
    char path[CIEL_PATH_MAX];
    if (!ciel_path(CIEL_APP_BUNDLE, "lib/win", path, sizeof(path)))
        discover(s, path, true);
    discover(s, "/system/lib/win", false);
}

static const char *bridge(unsigned index, void *ctx)
{
    settings_t *s = ctx;
    return s->dlls[index].name;
}

/* Rebuild only the controls on the active page. The draft survives page
 * changes, and Tab never focuses a hidden field. */
static void select_page(ciel_widget_view_t *ui, int page)
{
    settings_t *s = ui->context;
    s->page = page;
    ui->count = 1;
    ui->focused = ui->hot = ui->dragging = -1;
    if (page == GENERAL) {
        int check = ciel_widget_add(ui, 0, CIEL_WIDGET_CHECKBOX, ENABLE, NULL, 0, 0, 0);
        if (check < 0) {
            s->done = true;
            return;
        }
        ui->nodes[check].value = s->rule.enabled;
        ui->focused = check;
    } else if (page == RULES) {
        ciel_widget_field(ui, 0, EXTENSIONS, s->rule.extensions, sizeof(s->rule.extensions), 0);
        ciel_widget_field(ui, 0, MAGIC, s->rule.magic, sizeof(s->rule.magic), 0);
        ciel_widget_add(ui, 0, CIEL_WIDGET_BUTTON, DEFAULTS, "Reset rules", 0, 0, 0);
    } else {
        libraries(s);
        s->list = ciel_widget_list(ui, 0, BRIDGES, 0, 0);
        if (s->list < 0) {
            s->done = true;
            return;
        }
        ciel_widget_list_model(ui, s->list, bridge, s->count, 0);
        ciel_widget_add(ui, 0, CIEL_WIDGET_BUTTON, REFRESH, "Refresh", 0, 0, 0);
    }
    ciel_widget_add(ui, 0, CIEL_WIDGET_BUTTON, CANCEL, "Cancel", 0, 0, 0);
    ciel_widget_add(ui, 0, CIEL_WIDGET_BUTTON, SAVE, "Save", 0, 0, 0);
    ui->dirty = true;
}

static void place(ciel_widget_t *node, int x, int y, int w, int h)
{
    node->x = x;
    node->y = y;
    node->width = w;
    node->height = h;
}

static void layout(ciel_widget_view_t *ui, void *ctx)
{
    settings_t *s = ctx;
    int w = ui->width, h = ui->height;
    int button = w < 280 ? 58 : w < 320 ? 70 : 82;
    s->tabs = (ciel_box_t){10, 8, w - 20, 27};
    ciel_tabs_layout(s->tabs, s->edges, PAGES);
    for (unsigned i = 1; i < ui->count; i++) {
        ciel_widget_t *n = &ui->nodes[i];
        if (w < 248 || h < 196) {
            place(n, 0, 0, 0, 0);
            continue;
        }
        switch (n->id) {
        case ENABLE:
            n->text = w < 332 ? "Enable PE32 programs" : "Enable Windows programs (PE32)";
            place(n, 24, h < 225 ? 47 : 58, w - 48, 24);
            break;
        case EXTENSIONS: place(n, 24, h < 258 ? 62 : 73, w - 48, h < 215 ? 22 : 28); break;
        case MAGIC: place(n, 24, h < 215 ? 106 : h < 258 ? 116 : 149, w - 48, h < 215 ? 22 : 28); break;
        case BRIDGES: place(n, 22, h < 250 ? 72 : 94, w - 44, h - (h < 250 ? 154 : 178)); break;
        case REFRESH:
        case DEFAULTS:
            n->text = n->id == REFRESH ? "Refresh" : w < 280 ? "Reset" : "Reset rules";
            place(n, 10, h - 36, w < 280 ? 78 : 104, 27);
            break;
        case CANCEL: place(n, w - 18 - 2 * button, h - 36, button, 27); break;
        case SAVE: place(n, w - 10 - button, h - 36, button, 27); break;
        }
    }
}

static void paint_general(ciel_canvas_t *c, const settings_t *s, int w, int h)
{
    const ciel_gui_theme_t *t = c->theme;
    bool compact = h < 225;
    int y = compact ? 106 : 147;
    ciel_canvas_text(c, 46, compact ? 74 : 90, w - 64,
                     w < 402 ? "For this profile only." : "Run .exe files from Files or the terminal.",
                     t->foreground);
    if (!compact && w >= 402)
        ciel_canvas_text(c, 46, 110, w - 64, "This setting only affects your profile.", t->foreground);
    if (s->notice)
        return;
    ciel_canvas_fill(c, 24, y, w - 48, 1, t->border);
    ciel_canvas_icon(c, "warning", 24, y + 16, 16);
    ciel_canvas_text(c, 46, y + 16, w - 62, w < 300 ? "Use trusted apps only." :
                     "Only run programs you trust.", t->foreground);
    if (h >= 267 && w >= 414)
        ciel_canvas_text(c, 46, y + 38, w - 62, "They have the same access as your Ciel apps.", t->foreground);
}

static void paint_rules(ciel_canvas_t *c, const settings_t *s, int w, int h)
{
    const ciel_gui_theme_t *t = c->theme;
    ciel_canvas_text(c, 24, h < 258 ? 44 : 51, w - 48, "File extensions", t->foreground);
    ciel_canvas_text(c, 24, h < 215 ? 88 : h < 258 ? 98 : 127, w - 48, "Magic bytes (hex)", t->foreground);
    if (h >= 258 && !s->notice) {
        ciel_canvas_text(c, 24, 105, w - 48, w < 410 ? "Example: exe,bin" :
                         "Separate extensions with commas, e.g. exe,bin", t->muted);
        ciel_canvas_text(c, 24, 181, w - 48, w < 410 ? "Example: 4D5A (MZ)" :
                         "Match the start of a file, e.g. 4D5A for MZ", t->muted);
    }
    if ((h >= 284 || (h >= 228 && h < 258)) && !s->notice) {
        int y = h < 258 ? 158 : 211;
        ciel_canvas_icon(c, "info", 24, y, 16);
        ciel_canvas_text(c, 46, y, w - 66, w < 420 ? "Either rule can match." :
                         "Either rule can match. ELF stays native.", t->foreground);
    }
}

static void paint_dlls(ciel_canvas_t *c, const settings_t *s, const ciel_widget_t *list)
{
    const ciel_gui_theme_t *t = c->theme;
    int x = list->x, w = list->width;
    char text[80];
    snprintf(text, sizeof(text), w < 250 ? "DLL bridges (%u)" : "Installed DLL bridges (%u)", s->count);
    ciel_canvas_icon(c, "chip", x, 49, 16);
    ciel_canvas_text(c, x + 22, 49, w - 22, text, t->foreground);
    int split = w * 2 / 5;
    if (list->y >= 94) {
        ciel_canvas_fill(c, x, 74, w, 20, t->panel);
        ciel_canvas_frame(c, x, 74, w, 21, t->border);
        ciel_canvas_text(c, x + 9, 76, w - 18, "Windows DLL", t->foreground);
        if (w >= 320)
            ciel_canvas_text(c, x + split, 76, w - split, "Ciel bridge", t->foreground);
    }
    if (!s->count) {
        ciel_canvas_text(c, x + 10, 85, w - 20, "No bridges found.", t->muted);
        return;
    }
    if (w >= 320) {
        ciel_rows_t rows = {list->y + 4, 20, list->scroll, (list->height - 8) / 20, s->count};
        ciel_range_t visible = ciel_canvas_rows(c, rows);
        for (int i = visible.begin; i < visible.end; i++) {
            int y = rows.top + (i - rows.first) * rows.step;
            bool selected = (unsigned)i == list->selected;
            ciel_canvas_fill(c, x + split - 8, y, w - split + 6, 20,
                             selected ? t->selection : t->surface);
            ciel_canvas_text(c, x + split, y + 2, w - split - 4, s->dlls[i].file,
                             selected ? t->accent_text : t->muted);
        }
    }
    const bridge_t *item = &s->dlls[list->selected];
    snprintf(text, sizeof(text), "%s%s", item->bundled ? "Bundle: lib/win/" : "/system/lib/win/", item->file);
    if (!s->notice)
        ciel_canvas_text(c, x, list->y + list->height + 10, w, w < 320 ? item->file : text, t->muted);
}

static void paint(ciel_widget_view_t *ui, ciel_canvas_t *c, void *ctx)
{
    static const char *const tabs[] = {"General", "Recognition", "DLLs"};
    static const char *const small[] = {"General", "Rules", "DLLs"};
    settings_t *s = ctx;
    int w = ui->width, h = ui->height;
    const ciel_gui_theme_t *t = c->theme;
    if (w < 248 || h < 196) {
        ciel_canvas_text(c, 10, 16, w - 20, "Enlarge the window", t->foreground);
        return;
    }
    ciel_canvas_frame(c, 10, 34, w - 20, h - 79, t->border);
    ciel_canvas_tabs(c, s->edges, s->tabs.y, s->tabs.height, w < 330 ? small : tabs, PAGES, s->page);
    if (s->page == GENERAL)
        paint_general(c, s, w, h);
    else if (s->page == RULES)
        paint_rules(c, s, w, h);
    else
        paint_dlls(c, s, &ui->nodes[s->list]);
    if (s->notice)
        ciel_canvas_text(c, 24, h - 67, w - 48, s->notice, t->danger);
    else if (s->page == GENERAL && w >= 330)
        ciel_canvas_text(c, 14, h - 30, w - 210, s->rule.enabled != s->saved.enabled ||
                         strcmp(s->rule.extensions, s->saved.extensions) ||
                         strcmp(s->rule.magic, s->saved.magic) ? "Unsaved changes" : "Ctrl+S to save", t->muted);
}

static void action(ciel_widget_view_t *ui, unsigned id, void *ctx)
{
    settings_t *s = ctx;
    if (id == ENABLE) {
        s->rule.enabled = ui->nodes[ui->focused].value;
        ui->dirty = true;
    } else if (id == REFRESH)
        select_page(ui, DLLS);
    else if (id == DEFAULTS) {
        strcpy(s->rule.extensions, "exe");
        strcpy(s->rule.magic, "4D5A");
        s->notice = NULL;
        select_page(ui, RULES);
    } else if (id == CANCEL)
        s->done = true;
    if (id != SAVE)
        return;
    int rc = ciel_runner_save(&s->rule);
    if (!rc)
        s->done = true;
    else {
        if (rc == CIEL_ERR_INVALID)
            select_page(ui, RULES);
        s->notice = rc == CIEL_ERR_INVALID ? "Check rules and hex pairs" : "Could not save settings.";
        ui->dirty = true;
    }
}

static int panel(settings_t *s)
{
    ciel_widget_view_t *ui = calloc(1, sizeof(*ui));
    if (!ui || ciel_widget_open(ui, "WinRun Settings", 452, 310) < 0) {
        libraries(s);
        printf("PE32 (Windows): %s\nUse winrun --enable or winrun --disable.\n",
               s->rule.enabled ? "enabled" : "disabled");
        for (unsigned i = 0; i < s->count; i++)
            puts(s->dlls[i].name);
        free(ui);
        return 0;
    }
    ui->context = s;
    ui->on_action = action;
    ui->on_layout = layout;
    ui->on_paint = paint;
    s->saved = s->rule;
    select_page(ui, GENERAL);
    ciel_gui_event_t event;
    while (!s->done && ciel_widget_pump(ui, &event) == 1) {
        if (event.type == CIEL_GUI_CLOSE ||
            (event.type == CIEL_GUI_KEY && event.code == CIEL_KEY_ESCAPE))
            break;
        if ((ui->width < 248 || ui->height < 196) && event.type != CIEL_GUI_RESIZE)
            continue;
        int page = ciel_tabs_event(s->tabs, s->edges, PAGES, s->page, &event);
        if (ui->popup.count)
            ciel_widget_event(ui, &event);
        else if (page >= 0) {
            s->notice = NULL;
            select_page(ui, page);
        } else if (event.type == CIEL_GUI_KEY && (event.mods & CIEL_MOD_CTRL) &&
                   (event.code == 's' || event.ch == 's' || event.ch == 19))
            action(ui, SAVE, s);
        else {
            unsigned selected = s->page == DLLS ? ui->nodes[s->list].selected : 0;
            ciel_widget_event(ui, &event);
            if (!s->done && s->page == DLLS && selected != ui->nodes[s->list].selected)
                ui->dirty_footer = 84;
        }
    }
    ciel_widget_close(ui);
    free(ui);
    return 0;
}

static void paint_disabled(ciel_widget_view_t *ui, ciel_canvas_t *canvas, void *ctx)
{
    (void)ctx;
    ciel_canvas_icon(canvas, "terminal", 16, 18, 32);
    ciel_canvas_text(canvas, 60, 16, ui->width - 70, "PE32 (Windows) executables", ui->theme.foreground);
    ciel_canvas_text(canvas, 60, 36, ui->width - 70, "are disabled on this system", ui->theme.foreground);
    ciel_canvas_text(canvas, 60, 72, ui->width - 70, "Open WinRun settings", ui->theme.accent);
    ciel_canvas_fill(canvas, 60, 89, 160, 1, ui->theme.accent);
}

static void blocked(settings_t *s)
{
    fprintf(stderr, DISABLED "\nOpen settings: winrun\n");
    ciel_widget_view_t *ui = calloc(1, sizeof(*ui));
    if (!ui || ciel_widget_open(ui, "WinRun - Execution disabled", 384, 138) < 0) {
        free(ui);
        return;
    }
    ui->on_paint = paint_disabled;
    ciel_gui_event_t e;
    bool open = false;
    while (ciel_widget_pump(ui, &e) == 1) {
        if (e.type == CIEL_GUI_CLOSE || (e.type == CIEL_GUI_KEY && e.code == CIEL_KEY_ESCAPE))
            break;
        if ((e.type == CIEL_GUI_KEY && (e.code == CIEL_KEY_ENTER || e.ch == ' ')) ||
            (e.type == CIEL_GUI_MOUSE && (e.code & CIEL_GUI_MOUSE_LEFT) &&
             e.x >= 60 && e.x < 220 && e.y >= 68 && e.y < 94)) {
            open = true;
            break;
        }
    }
    ciel_widget_close(ui);
    free(ui);
    if (open)
        panel(s);
}

int winrun_settings(int argc, char **argv, int inspect)
{
    if (inspect)
        return -1;
    settings_t s = {0};
    bool loaded = ciel_runner_load("winrun", &s.rule);
    int status = 0;
    if (argc == 1)
        status = panel(&s);
    else if (argc == 2 && (!strcmp(argv[1], "--enable") || !strcmp(argv[1], "--disable"))) {
        s.rule.enabled = !strcmp(argv[1], "--enable");
        if (!loaded || ciel_runner_save(&s.rule)) {
            fprintf(stderr, "[win] cannot save settings\n");
            return 1;
        }
        printf("PE32 (Windows): %s\n", s.rule.enabled ? "enabled" : "disabled");
    } else if (!loaded || !s.rule.enabled) {
        blocked(&s);
        status = 126;
    } else
        status = -1;
    free(s.dlls);
    return status;
}
