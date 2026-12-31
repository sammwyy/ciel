#include <ciel/runner.h>
#include <ciel/widgets.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "settings.h"

#define DISABLED "PE32 (Windows) executables are disabled on this system"
enum { SAVE = 1, CANCEL, ENABLE, EXTENSIONS, MAGIC, BRIDGES };

typedef struct {
    ciel_runner_t rule;
    unsigned count;
    char (*dlls)[CIEL_NAME_MAX];
    int checkbox, notice;
    bool done;
} settings_t;

/* Enumerate installed candidates without running third-party initializers. */
static void discover(settings_t *s, const char *path)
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
        for (i = 0; i < s->count && strcmp(s->dlls[i], name); i++)
            ;
        if (i < s->count)
            continue;
        void *list = realloc(s->dlls, (s->count + 1) * sizeof(*s->dlls));
        if (!list)
            break;
        s->dlls = list;
        strcpy(s->dlls[s->count++], name);
    }
    ciel_close(dir);
}

static void libraries(settings_t *s)
{
    char path[CIEL_PATH_MAX];
    if (!ciel_path(CIEL_APP_BUNDLE, "lib/win", path, sizeof(path)))
        discover(s, path);
    discover(s, "/system/lib/win");
}

static const char *bridge(unsigned index, void *ctx)
{
    settings_t *s = ctx;
    return s->dlls[index];
}

static void action(ciel_widget_view_t *ui, unsigned id, void *ctx)
{
    settings_t *s = ctx;
    if (id == CANCEL)
        s->done = true;
    if (id != SAVE)
        return;
    s->rule.enabled = ui->nodes[s->checkbox].value;
    int rc = ciel_runner_save(&s->rule);
    if (!rc)
        s->done = true;
    else {
        ui->nodes[s->notice].text = rc == CIEL_ERR_INVALID ?
            "Check extensions and pairs of hex digits." : "Could not save settings.";
        ui->dirty = true;
    }
}

static int panel(settings_t *s)
{
    libraries(s);
    ciel_widget_view_t *ui = calloc(1, sizeof(*ui));
    if (!ui || ciel_widget_open(ui, "WinRun Settings", 462, 428) < 0) {
        printf("PE32 (Windows): %s\nUse winrun --enable or winrun --disable.\n",
               s->rule.enabled ? "enabled" : "disabled");
        for (unsigned i = 0; i < s->count; i++)
            puts(s->dlls[i]);
        free(ui);
        return 0;
    }
    ui->context = s;
    ui->on_action = action;
    int rc = 1;
    if (ciel_widget_add(ui, 0, CIEL_WIDGET_BANNER, 0, "Windows programs  /  PE32 i386", 0, 32, 0) < 0)
        goto out;
    s->checkbox = ciel_widget_add(ui, 0, CIEL_WIDGET_CHECKBOX, ENABLE,
                                  "Enable PE32 execution for this profile", 0, 22, 0);
    ui->nodes[s->checkbox].value = s->rule.enabled;
    ciel_widget_add(ui, 0, CIEL_WIDGET_LABEL, 0, "Only run programs and DLLs you trust.", 0, 16, 0);
    ciel_widget_add(ui, 0, CIEL_WIDGET_LABEL, 0, "Executable extensions (comma-separated)", 0, 16, 0);
    ciel_widget_field(ui, 0, EXTENSIONS, s->rule.extensions, sizeof(s->rule.extensions), 0);
    ciel_widget_add(ui, 0, CIEL_WIDGET_LABEL, 0, "Magic bytes (hex prefixes, comma-separated)", 0, 16, 0);
    ciel_widget_field(ui, 0, MAGIC, s->rule.magic, sizeof(s->rule.magic), 0);
    ciel_widget_add(ui, 0, CIEL_WIDGET_LABEL, 0, "Installed DLL bridges", 0, 16, 0);
    int list = ciel_widget_list(ui, 0, BRIDGES, 68, 1);
    ciel_widget_list_model(ui, list, bridge, s->count, 0);
    s->notice = ciel_widget_add(ui, 0, CIEL_WIDGET_LABEL, 0,
                               "Either rule matches. ELF always runs natively.", 0, 16, 0);
    int row = ciel_widget_add(ui, 0, CIEL_WIDGET_ROW, 0, NULL, 0, 44, 0);
    ciel_widget_add(ui, row, CIEL_WIDGET_BUTTON, CANCEL, "Cancel", 90, 26, 1);
    ciel_widget_add(ui, row, CIEL_WIDGET_BUTTON, SAVE, "Save  (Ctrl+S)", 130, 26, 1);
    ui->focused = s->checkbox;
    ciel_gui_event_t event;
    while (!s->done && ciel_widget_pump(ui, &event) == 1) {
        if (event.type == CIEL_GUI_CLOSE ||
            (event.type == CIEL_GUI_KEY && event.code == CIEL_KEY_ESCAPE))
            break;
        if (event.type == CIEL_GUI_KEY && (event.mods & CIEL_MOD_CTRL) &&
            (event.code == 's' || event.ch == 's' || event.ch == 19))
            action(ui, SAVE, s);
        else
            ciel_widget_event(ui, &event);
    }
    rc = 0;
out:
    ciel_widget_close(ui);
    free(ui);
    return rc;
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
    if (!ui || ciel_widget_open(ui, "WinRun - Execution disabled", 352, 138) < 0) {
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
