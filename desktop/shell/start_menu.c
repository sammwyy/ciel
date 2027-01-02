#include "internal.h"
#include "cascade.h"
#include <ciel/core/accounts.h>
#include <ciel/fs/path.h>
#include <ciel/fs/recent.h>
#include <ciel/mm/heap.h>

enum { HOME = 1, OPEN, LAUNCH, CLEAR, RUN, LOGOUT, POWER };
static cascade_t menu;
static menu_item_t *rows;
static recent_files_t *recent;

static void close_menu(void)
{
    if (!rows)
        return;
    wm_expose_rect(cascade_bounds(&menu));
    kfree(rows);
    kfree(recent);
    rows = NULL;
    recent = NULL;
    menu = (cascade_t){0};
    shell_damage.menu = false;
    shell_damage.taskbar = true;
}

size_t shell_build_menu(void)
{
    close_menu();
    size_t count, categories = 0;
    const app_entry_t *apps = catalog_entries(&count);
    const char *last = NULL;
    for (size_t i = 0; i < count; i++)
        if (apps[i].exec && (!last || strcmp(last, apps[i].category))) {
            last = apps[i].category;
            categories++;
        }
    return categories;
}

static const char *category_icon(const char *name)
{
    static const struct { const char *category, *icon; } icons[] = {
        {"Accessories", "menu_folder"}, {"Demos", "monitor"},
        {"Development", "terminal"}, {"Games", "app"},
        {"Graphics", "image"}, {"Internet", "network"},
        {"Multimedia", "music"}, {"Office", "text"},
        {"System", "computer"}, {"Utilities", "settings"}
    };
    for (size_t i = 0; i < ARRAY_SIZE(icons); i++)
        if (!strcmp(name, icons[i].category))
            return icons[i].icon;
    return "folder";
}

static const char *file_icon(const char *path)
{
    if (path_has_suffix(path, ".wav") || path_has_suffix(path, ".ogg"))
        return "audio_file";
    if (path_has_suffix(path, ".bmp") || path_has_suffix(path, ".png") ||
        path_has_suffix(path, ".jpg") || path_has_suffix(path, ".jpeg"))
        return "image_file";
    return "text";
}

static void activate(const menu_item_t *item)
{
    unsigned action = item->action;
    const char *arg = item->argument;
    char path[FS_PATH_MAX];
    if (action == OPEN)
        strlcpy(path, arg, sizeof(path));
    close_menu();
    switch (action) {
    case HOME: shell_open_path(known_path(CIEL_PATH_HOME)); break;
    case OPEN: shell_open_path(path); break;
    case LAUNCH: shell_launch_id(arg); break;
    case CLEAR:
        if (!recent_clear())
            desktop_notify("Could not clear recent files");
        break;
    case RUN: shell_launch_tool("run"); break;
    case LOGOUT: shell_confirm_power(true); break;
    case POWER: shell_confirm_power(false); break;
    }
}

static void open_context(const menu_item_t *item, int x, int y)
{
    if (item->action != LAUNCH || !item->argument || !*item->argument)
        return;
    char app_id[CIEL_NAME_MAX];
    strlcpy(app_id, item->argument, sizeof(app_id));
    close_menu();
    shell_open_app_menu(x, y, app_id);
}

static int recent_rows(menu_item_t *items)
{
    if (preferences_shell() & CIEL_HIDE_RECENT) {
        items[0] = (menu_item_t){ .label = "History hidden" };
        return 1;
    }
    recent = recent_load();
    if (!recent || !recent->count) {
        items[0] = (menu_item_t){ .label = "No recent files" };
        return 1;
    }
    int n = 0;
    for (unsigned i = 0; i < recent->count; i++) {
        const char *path = recent->paths[i];
        items[n++] = (menu_item_t){ .label = path_basename(path), .icon = file_icon(path),
                                    .action = OPEN, .argument = path };
    }
    n++; /* separator */
    items[n++] = (menu_item_t){ .label = "Clear History", .icon = "delete", .action = CLEAR };
    return n;
}

void shell_menu_toggle(void)
{
    if (rows) {
        close_menu();
        return;
    }
    shell_popup_close();
    shell_tooltip_hide();
    static const menu_item_t system[] = {
        {0},
        {.label = "Settings", .icon = "settings", .action = LAUNCH, .argument = APP_SETTINGS},
        {.label = "Run...", .icon = "terminal", .action = RUN},
        {0},
        {.label = "Log Out...", .icon = "logout", .action = LOGOUT},
        {.label = "Shut Down...", .icon = "power", .action = POWER}
    };
    size_t count, groups = shell_build_menu();
    const app_entry_t *apps = catalog_entries(&count);
    /* The catalog is sorted by category then name. Drop all borrowed strings
     * together when its generation changes. */
    size_t main_count = 3 + groups + ARRAY_SIZE(system);
    rows = kcalloc(main_count + groups + count + RECENT_LIMIT + 2, sizeof(*rows));
    if (!rows) {
        desktop_notify("Not enough memory for Start");
        return;
    }
    menu_item_t *cats = rows + main_count, *entries = cats + groups;
    menu_item_t *files = entries + count;
    int c = 0;
    const char *last = NULL;
    for (size_t i = 0; i < count; i++) {
        const app_entry_t *app = apps + i;
        if (!app->exec)
            continue;
        if (!last || strcmp(last, app->category)) {
            last = app->category;
            cats[c++] = (menu_item_t){ .label = !strcmp(last, "System") ? "System Tools" : last,
                                       .icon = category_icon(last), .children = entries };
        }
        *entries++ = (menu_item_t){ .label = app->name, .icon = app->icon_name,
                                    .action = LAUNCH, .argument = app->id };
        cats[c - 1].count++;
    }
    rows[0] = (menu_item_t){ .label = account_current()->username, .icon = "home",
                             .action = HOME, .badge = "ciel" };
    rows[1] = (menu_item_t){ .label = "Recent Files", .icon = "file",
                             .children = files, .count = recent_rows(files) };
    memcpy(rows + 3, cats, c * sizeof(*cats));
    memcpy(rows + 3 + c, system, sizeof(system));
    int bottom = shell_taskbar_rect().y - 2;
    if (cascade_height(rows, main_count) > bottom && c > 1) {
        rows[3] = (menu_item_t){ .label = "Applications", .icon = "app",
                                 .children = cats, .count = c };
        memcpy(rows + 4, system, sizeof(system));
        main_count = 4 + ARRAY_SIZE(system);
    }
    int sx = shell_start_button_rect().x;
    if (sx < 2) sx = 2;
    if (sx + 220 > gfx_width()) sx = MAX(2, gfx_width() - 220);
    cascade_open(&menu, rows, main_count, sx, bottom, activate);
    menu.context = open_context;
    shell_damage.taskbar = shell_damage.menu = true;
}

bool shell_menu_visible(void) { return rows != NULL; }
rect_t shell_menu_frame_rect(void) { return cascade_bounds(&menu); }

void shell_draw_menu(void)
{
    gfx_clip_reset();
    cascade_draw(&menu);
    shell_damage.menu = false;
}

void shell_menu_tick(void)
{
    if (rows && cascade_tick(&menu))
        shell_damage.menu = true;
}

static void changed(rect_t before)
{
    if (!rows)
        return;
    rect_t after = cascade_bounds(&menu);
    if (before.w != after.w || before.h != after.h || before.y != after.y)
        wm_expose_rect(before);
    shell_damage.menu = true;
}

bool shell_menu_key(const key_event_t *ev)
{
    if (!rows)
        return false;
    if (ev->code == KEY_ESCAPE || ev->code == KEY_SUPER || ev->code == KEY_F12 ||
        (ev->mods & KMOD_SUPER)) {
        close_menu();
        return !(ev->mods & KMOD_SUPER) || ev->code == KEY_SUPER;
    }
    rect_t before = cascade_bounds(&menu);
    cascade_key(&menu, ev->code);
    changed(before);
    return true;
}

bool shell_menu_mouse(const mouse_event_t *ev)
{
    if (!rows)
        return false;
    rect_t before = cascade_bounds(&menu);
    if (cascade_mouse(&menu, ev))
        changed(before);
    else if (ev->pressed)
        close_menu();
    return true;
}
