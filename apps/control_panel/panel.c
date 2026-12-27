#include "panel.h"
#include <ciel/string.h>
#include <ciel/widgets.h>

static const struct {
    const char *key, *title, *icon, *description;
} sections[SECTION_COUNT] = {
    [DISPLAY] = {"display", "Display", "monitor", "Change screen resolution and color depth."},
    [APPEARANCE] = {"appearance", "Appearance", "palette", "Choose your desktop background."},
    [DEFAULTS] = {"defaults", "Defaults", "defaults", "Choose default apps and file associations."},
    [SOUNDS] = {"sounds", "Sounds", "sounds", "Adjust volume and mute audio output."},
    [MOUSE] = {"mouse", "Mouse", "mouse", "Adjust pointer speed."},
    [KEYBOARD] = {"keyboard", "Keyboard", "keys", "Select your keyboard layout."},
    [HARDWARE] = {"hardware", "Hardware", "computer", "View hardware and memory information."},
    [DRIVES] = {"drives", "Drives", "disk", "Browse mounted volumes in Files."},
    [NETWORK] = {"network", "Network", "connections", "Configure IP, DNS and network connectivity."},
    [USERS] = {"users", "Users", "accounts", "View local accounts and groups."},
    [DATETIME] = {"datetime", "Date & Time", "datetime", "View the system clock and uptime."},
    [ABOUT] = {"about", "About Ciel", "ciel", "View Ciel version and credits."},
};

static ciel_widget_view_t view;
static const char *const groups[] = {"Desktop", "Hardware", "System"};
static const char *const menus[] = {"File", "View", "Help"};
static const char *const actions[][2] = {
    {"Open", "Close"}, {"Large icons", "Small icons"}, {"Keyboard help", "About Ciel"}
};
static int selected, menu = -1, item;
static bool small, help;
static const char *error;

static int launch(int index)
{
    if (index == ABOUT || index == HARDWARE)
        return ciel_app_launch(index == ABOUT ? "org.ciel.about" : "org.ciel.sysinfo", NULL);
    if (index == DRIVES) {
        char path[CIEL_PATH_MAX];
        if (ciel_path(CIEL_PATH_VOLUMES, NULL, path, sizeof(path)) < 0)
            return CIEL_APP_IO;
        return ciel_launch_default("file_manager", path);
    }
    return ciel_app_launch("org.ciel.control_panel", sections[index].key);
}

static void open_section(int index)
{
    selected = index;
    int result = launch(index);
    error = result < 0 ? ciel_launch_message(result) : NULL;
}

enum { BAR = 24, MENU_W = 150, COLUMNS = 4 };

static int row_height(void)
{
    return ((int)view.height - 2 * BAR - 8) / 3;
}

static void paint(ciel_widget_view_t *v, ciel_canvas_t *c, void *context)
{
    (void)context;
    const ciel_gui_theme_t *t = &v->theme;
    int w = v->width, h = v->height, row = row_height();
    int cell = (w - 32) / COLUMNS;
    int size = small || row < 98 ? 32 : 48;
    ciel_canvas_fill(c, 0, 0, w, h, 0xffffff);
    ciel_canvas_gradient(c, 0, 0, w, BAR, t->background, t->panel);
    ciel_canvas_fill(c, 0, BAR - 1, w, 1, t->border);
    for (int i = 0; i < 3; i++) {
        int x = 4 + i * 52;
        if (menu == i)
            ciel_canvas_fill(c, x, 1, 50, BAR - 2, t->selection);
        ciel_canvas_text(c, x + 8, 4, 40, menus[i], menu == i ? 0xffffff : 0x101010);
        int y = BAR + 8 + i * row;
        int line = 24 + (int)strlen(groups[i]) * 8;
        ciel_canvas_text(c, 16, y, w - 32, groups[i], 0x101010);
        ciel_canvas_fill(c, line, y + 8, w - line - 16, 1, t->border);
        ciel_canvas_fill(c, line, y + 9, w - line - 16, 1, t->background);
        int iy = y + 18 + (row - 24 - size - 24) / 2;
        for (int col = 0; col < COLUMNS; col++) {
            int index = i * COLUMNS + col;
            int cx = 16 + cell * col + cell / 2;
            const char *label = sections[index].title;
            int lw = (int)strlen(label) * 8;
            ciel_canvas_icon(c, sections[index].icon, cx - size / 2, iy, size);
            if (selected == index)
                ciel_canvas_gradient(c, cx - lw / 2 - 6, iy + size + 4, lw + 12,
                                     21, 0x4676cc, 0x214fa9);
            ciel_canvas_text(c, cx - lw / 2, iy + size + 6, lw, label,
                             selected == index ? 0xffffff : 0x101010);
        }
    }
    ciel_canvas_gradient(c, 0, h - BAR, w, BAR, t->background, t->panel);
    ciel_canvas_fill(c, 0, h - BAR, w, 1, t->border);
    ciel_canvas_text(c, 10, h - BAR + 5, w - 24, error ? error :
                     sections[selected].description, error ? t->danger : t->foreground);
    if (menu >= 0) {
        int x = 4 + menu * 52;
        ciel_canvas_fill(c, x + 2, BAR + 2, MENU_W, 52, t->border);
        ciel_canvas_fill(c, x, BAR, MENU_W, 52, t->panel_light);
        ciel_canvas_frame(c, x, BAR, MENU_W, 52, t->border);
        for (int r = 0; r < 2; r++) {
            int y = BAR + 2 + r * BAR;
            if (item == r)
                ciel_canvas_fill(c, x + 2, y, MENU_W - 4, BAR, t->selection);
            if (menu == 1 && small == (r != 0))
                ciel_canvas_fill(c, x + 8, y + 10, 5, 5, r == item ? 0xffffff : t->accent);
            ciel_canvas_text(c, x + 22, y + 4, MENU_W - 24, actions[menu][r],
                             r == item ? 0xffffff : t->foreground);
        }
    }
    if (help) {
        int x = (w - 322) / 2, y = (h - 158) / 2;
        ciel_canvas_fill(c, x, y, 322, 158, t->background);
        ciel_canvas_frame(c, x, y, 322, 158, t->border);
        ciel_canvas_gradient(c, x + 1, y + 1, 320, 24, t->accent, t->selection);
        ciel_canvas_text(c, x + 10, y + 5, 298, "Keyboard help", 0xffffff);
        ciel_canvas_text(c, x + 14, y + 39, 298, "Arrows: select    Enter: open", t->foreground);
        ciel_canvas_text(c, x + 14, y + 62, 298, "Ctrl+R: Display   Ctrl+D: Defaults", t->foreground);
        ciel_canvas_text(c, x + 14, y + 85, 298, "Esc: close the active window", t->foreground);
        ciel_canvas_button(c, x + 121, y + 117, 80, 26, "OK", true);
    }
}

static bool menu_action(void)
{
    int which = menu;
    menu = -1;
    if (!which && item)
        return false;
    if (!which)
        open_section(selected);
    else if (which == 1)
        small = item != 0;
    else if (item)
        open_section(ABOUT);
    else
        help = true;
    return true;
}

static bool handle(ciel_gui_event_t e)
{
    if (e.type == CIEL_GUI_CLOSE)
        return false;
    if (e.type == CIEL_GUI_CHILD_EXIT) {
        int status = 0;
        ciel_wait(e.code, &status);
        if (status)
            error = "Could not open the window. Check free memory.";
        return true;
    }
    bool click = e.type == CIEL_GUI_MOUSE && e.code == CIEL_GUI_MOUSE_LEFT;
    if (!click && e.type != CIEL_GUI_KEY)
        return true;
    error = NULL;
    if (help) {
        help = false;
        return true;
    }
    if (click) {
        if (e.y >= 0 && e.y < BAR && e.x >= 4 && e.x < 160) {
            int index = (e.x - 4) / 52;
            menu = menu == index ? -1 : index;
            item = 0;
        } else if (menu >= 0) {
            int dx = e.x - 4 - menu * 52, dy = e.y - BAR - 2;
            if (dx >= 0 && dx < MENU_W && dy >= 0 && dy < BAR * 2) {
                item = dy / BAR;
                return menu_action();
            }
            menu = -1;
        } else {
            int dx = e.x - 16, dy = e.y - BAR - 8;
            int cell = ((int)view.width - 32) / COLUMNS, row = row_height();
            if (dx >= 0 && dx < COLUMNS * cell && dy >= 0 && dy < 3 * row &&
                dy % row >= 17)
                open_section(dy / row * COLUMNS + dx / cell);
        }
    } else if (menu >= 0) {
        if (e.code == CIEL_KEY_ESCAPE) menu = -1;
        if (e.code == CIEL_KEY_DOWN || e.code == CIEL_KEY_UP) item ^= 1;
        if (e.code == CIEL_KEY_LEFT) menu = (menu + 2) % 3;
        if (e.code == CIEL_KEY_RIGHT) menu = (menu + 1) % 3;
        if (e.code == CIEL_KEY_ENTER) return menu_action();
    } else if (e.mods & CIEL_MOD_CTRL) {
        if (e.ch == 'r' || e.ch == 'R') open_section(DISPLAY);
        if (e.ch == 'd' || e.ch == 'D') open_section(DEFAULTS);
    } else {
        switch (e.code) {
        case CIEL_KEY_ESCAPE: return false;
        case CIEL_KEY_LEFT: selected += SECTION_COUNT - 1; break;
        case CIEL_KEY_RIGHT:
        case CIEL_KEY_TAB: selected++; break;
        case CIEL_KEY_UP: selected += SECTION_COUNT - COLUMNS; break;
        case CIEL_KEY_DOWN: selected += COLUMNS; break;
        case CIEL_KEY_ENTER: open_section(selected); break;
        }
        selected %= SECTION_COUNT;
    }
    return true;
}

int main(int argc, char **argv)
{
    if (argc == 2) {
        for (int i = 0; i < SECTION_COUNT; i++) {
            if (strcmp(argv[1], sections[i].key))
                continue;
            if (i == HARDWARE || i == DRIVES || i == ABOUT)
                return launch(i) < 0;
            return settings_dialog(i, sections[i].title, sections[i].icon);
        }
        const char usage[] = "settings [display|appearance|defaults|sounds|mouse|keyboard|"
                             "hardware|drives|network|users|datetime|about]\n";
        ciel_write(2, usage, sizeof(usage) - 1);
        return 2;
    }
    bool roomy = ciel_widget_roomy();
    if (ciel_widget_open(&view, "Settings", roomy ? 500 : 418, roomy ? 548 : 390) < 0)
        return 1;
    view.on_paint = paint;
    ciel_gui_event_t event;
    while (ciel_widget_flush(&view) == 0 && ciel_gui_event(view.handle, &event) == 1) {
        if (!handle(event))
            break;
        view.dirty = true;
    }
    ciel_widget_close(&view);
    return 0;
}
