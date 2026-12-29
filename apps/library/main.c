#include <ciel/widgets.h>
#include <stdio.h>
#include <string.h>
#include "pkg.h"

static int usage(void)
{
    puts("pkg repo [--global] [URL [PUBLIC_KEY] | reset]");
    puts("pkg update | search [TERM] | category NAME");
    puts("pkg info ID | install ID|./FILE.cpkg | remove ID | list | verify [ID]");
    puts("pkg upgrade | autoremove");
    return 0;
}

static int command(int argc, char **argv)
{
    if (argc < 2 || !strcmp(argv[1], "help"))
        return usage();
    const char *op = argv[1], *arg = argc > 2 ? argv[2] : NULL;
    if (!strcmp(op, "repo")) {
        bool global = arg && !strcmp(arg, "--global");
        int first = global ? 3 : 2;
        if (argc == first) {
            pkg_repo_t repo;
            if (pkg_repo(global, &repo))
                return -1;
            printf("%s (%s)\n%s\n", repo.url, repo.source, repo.key);
            return 0;
        }
        if (argc == first + 1 && !strcmp(argv[first], "reset"))
            return pkg_set_repo(global, NULL, NULL);
        if (argc <= first + 2)
            return pkg_set_repo(global, argv[first], argc == first + 2 ? argv[first + 1] : NULL);
        usage();
        return 1;
    }
    bool local = !strcmp(op, "list") || !strcmp(op, "remove") || !strcmp(op, "verify") ||
                 !strcmp(op, "autoremove") || !strcmp(op, "update");
    if (pkg_load(local))
        return -1;
    if (!strcmp(op, "update") && argc == 2)
        return pkg_update();
    if (!strcmp(op, "install") && argc == 3)
        return pkg_install(arg);
    if (!strcmp(op, "remove") && argc == 3)
        return pkg_remove(arg);
    if (!strcmp(op, "verify") && argc <= 3)
        return pkg_verify(arg);
    if (!strcmp(op, "upgrade") && argc == 2)
        return pkg_upgrade();
    if (!strcmp(op, "autoremove") && argc == 2)
        return pkg_autoremove();
    if (!strcmp(op, "info") && argc == 3) {
        package_t *p = pkg_find(available, arg);
        if (!p) {
            puts("Package unavailable");
            return 1;
        }
        printf("%s %s-%s (%s / %s)\n%s\nRequires Ciel %s\nDependencies %s\n"
               "Target %s\nDownload %s bytes\nSHA256 %s\n",
               p->id, p->version, p->revision, p->type, p->category, p->summary, p->system, p->deps,
               p->target, p->size, p->sha);
        return 0;
    }
    bool category = !strcmp(op, "category");
    if ((!strcmp(op, "list") && argc == 2) || (!strcmp(op, "search") && argc <= 3) ||
        (category && argc == 3)) {
        for (package_t *p = local ? installed : available; p; p = p->next)
            if (category ? !strcmp(p->category, arg) : pkg_matches(p, arg))
                printf("%s %s-%s %s %s%s\n", p->id, p->version, p->revision, p->category,
                       p->summary, p->automatic ? " [auto]" : "");
        return 0;
    }
    usage();
    return 1;
}

static ciel_widget_view_t ui;
static char query[48], status[192];
static int tab, selected, first, total;
static bool confirm, can_open;
static const char *tabs[] = {"Discover", "Installed", "Updates"};

static package_t *item(int index)
{
    int n = 0;
    package_t *result = NULL;
    for (package_t *p = tab == 1 ? installed : available; p; p = p->next) {
        if (!pkg_matches(p, query))
            continue;
        if (tab == 2) {
            package_t *old = pkg_find(installed, p->id);
            if (!old || pkg_compare(p, old) <= 0)
                continue;
        }
        if (n++ == index)
            result = p;
    }
    total = n;
    return result;
}

static int visible(void)
{
    int rows = (ui.height - 154) / 46;
    return rows < 1 ? 1 : rows;
}

static void paint(ciel_widget_view_t *view, ciel_canvas_t *c, void *ctx)
{
    (void)ctx;
    int w = view->width, h = view->height;
    ciel_gui_theme_t *t = &view->theme;
    ciel_canvas_fill(c, 0, 0, w, h, t->background);
    ciel_canvas_gradient(c, 0, 0, w, 54, t->accent_light, t->background);
    ciel_canvas_icon(c, "menu_folder", 14, 10, 32);
    ciel_canvas_text(c, 54, 18, 90, "Library", t->foreground);
    ciel_canvas_fill(c, 138, 11, w - 248, 29, t->surface);
    ciel_canvas_text(c, 146, 18, w - 264, *query ? query : "Type to filter packages...",
                     *query ? t->foreground : t->muted);
    ciel_canvas_button(c, w - 102, 11, 90, 29, "Refresh", false);
    for (int i = 0; i < 3; i++)
        ciel_canvas_button(c, 12 + i * 104, 53, 100, 28, tabs[i], i == tab);
    package_t *current = item(selected);
    for (int i = first; i < first + visible() && i < total; i++) {
        package_t *p = item(i);
        int y = 90 + (i - first) * 46;
        bool active = i == selected;
        if (active)
            ciel_canvas_selection(c, (ciel_box_t){12, y, w - 24, 45});
        uint32_t ink = active ? t->accent_text : t->foreground;
        char title[160];
        snprintf(title, sizeof(title), "%s   %s-%s   /   %s", p->id, p->version, p->revision,
                 p->category);
        ciel_canvas_text(c, 22, y + 5, w - 150, title, ink);
        ciel_canvas_text(c, 22, y + 24, w - 46, p->summary, active ? ink : t->muted);
        ciel_canvas_text(c, w - 124, y + 5, 104, pkg_find(installed, p->id) ? "Installed" : p->type,
                         ink);
    }
    if (!total)
        ciel_canvas_text(c, 22, 102, w - 44, "No matching packages", t->muted);
    ciel_canvas_fill(c, 12, h - 53, w - 24, 1, t->border);
    const char *message = *status ? status : "F5 refresh    Tab switch    Enter select";
    ciel_canvas_text(c, 14, h - 33, w - 144, message, t->foreground);
    if (current) {
        package_t *old = pkg_find(installed, current->id);
        const char *label = tab == 1                        ? "Remove"
                            : !old                          ? "Install"
                            : pkg_compare(current, old) > 0 ? "Upgrade"
                                                            : "Open";
        if (!strcmp(label, "Open")) {
            if (!can_open) {
                ciel_canvas_text(c, w - 118, h - 33, 106, "Installed", t->muted);
                return;
            }
        }
        ciel_canvas_button(c, w - 118, h - 42, 106, 30, confirm ? "Confirm" : label, true);
    }
}

static void reload(void)
{
    if (pkg_load(tab == 1))
        strlcpy(status, pkg_error, sizeof(status));
    pkg_unlock();
    first = selected = 0;
    confirm = false;
}

static void action(bool refresh)
{
    package_t *p = item(selected);
    if (!refresh && !p)
        return;
    char id[64] = "";
    if (!refresh) {
        strcpy(id, p->id);
        package_t *old = pkg_find(installed, id);
        if (tab != 1 && old && pkg_compare(p, old) <= 0) {
            ciel_app_info_t app;
            if (!ciel_app_info(old->target, &app) && app.graphical)
                strcpy(status, ciel_app_launch(old->target, NULL) < 0 ? "Launch failed" : "Opened");
            else
                strcpy(status, "Installed. Use from Terminal.");
            return;
        }
        if (!confirm) {
            snprintf(status, sizeof(status), "%s %s?", tab == 1 ? "Remove" : "Install", id);
            confirm = true;
            return;
        }
    }
    strcpy(status, refresh ? "Updating index..." : "Applying changes...");
    ui.dirty = true;
    ciel_widget_flush(&ui);
    int rc = pkg_load(refresh || tab == 1);
    if (!rc)
        rc = refresh ? pkg_update() : tab == 1 ? pkg_remove(id) : pkg_install(id);
    strlcpy(status, rc ? pkg_error : refresh ? "Index updated" : "Done", sizeof(status));
    reload();
}

static void select_tab(int i)
{
    tab = i;
    *query = *status = 0;
    reload();
}

static int graphical(void)
{
    if (ciel_widget_open(&ui, "Library", 530, 390) < 0)
        return 1;
    ui.on_paint = paint;
    reload();
    ciel_gui_event_t e;
    for (;;) {
        package_t *current = item(selected);
        ciel_app_info_t info;
        can_open = current && !strcmp(current->type, "app") &&
                   !ciel_app_info(current->target, &info) && info.graphical;
        if (ciel_widget_flush(&ui) < 0 || ciel_widget_read(&ui, &e) != 1)
            break;
        if (e.type == CIEL_GUI_CLOSE || (e.type == CIEL_GUI_KEY && e.code == CIEL_KEY_ESCAPE))
            break;
        int move = 0;
        if (e.type == CIEL_GUI_KEY) {
            unsigned n = strlen(query);
            if (e.code == CIEL_KEY_TAB)
                select_tab((tab + 1) % 3);
            else if (e.code == CIEL_KEY_F5)
                action(true);
            else if (e.code == CIEL_KEY_ENTER)
                action(false);
            else if (e.code == CIEL_KEY_DOWN || e.code == CIEL_KEY_UP)
                move = e.code == CIEL_KEY_DOWN ? 1 : -1;
            else {
                if (n && e.code == CIEL_KEY_BACKSPACE)
                    query[n - 1] = 0;
                else if (n + 1 < sizeof(query) && e.ch >= 32 && e.ch < 127) {
                    query[n] = e.ch;
                    query[n + 1] = 0;
                }
                first = selected = 0;
                confirm = false;
                *status = 0;
            }
        } else if (e.type == CIEL_GUI_MOUSE && (e.code & CIEL_GUI_MOUSE_LEFT)) {
            if (e.y >= 11 && e.y < 40 && e.x >= (int)ui.width - 102)
                action(true);
            else if (e.y >= 53 && e.y < 81 && e.x >= 12 && e.x < 324)
                select_tab((e.x - 12) / 104);
            else if (e.y >= (int)ui.height - 42 && e.x >= (int)ui.width - 118)
                action(false);
            else if (e.y >= 90 && e.y < 90 + visible() * 46)
                move = first + (e.y - 90) / 46 - selected;
        } else if (e.type == CIEL_GUI_MOUSE && e.ch)
            move = -(int)e.ch;
        if (move && total) {
            selected += move;
            if (selected < 0)
                selected = 0;
            if (selected >= total)
                selected = total - 1;
            if (selected < first)
                first = selected;
            if (selected >= first + visible())
                first = selected - visible() + 1;
            confirm = false;
            *status = 0;
        }
        ui.dirty = true;
    }
    ciel_widget_close(&ui);
    return 0;
}

int main(int argc, char **argv)
{
    int rc;
    if (argc > 1 || (argc && !strcmp(argv[0], "pkg"))) {
        rc = command(argc, argv);
        if (rc < 0)
            fprintf(stderr, "pkg: %s\n", pkg_error);
        else if (!rc && argc > 1 &&
                 (!strcmp(argv[1], "install") || !strcmp(argv[1], "update") ||
                  !strcmp(argv[1], "remove") || !strcmp(argv[1], "verify")))
            puts("OK");
    } else
        rc = graphical();
    pkg_close();
    return rc ? 1 : 0;
}
