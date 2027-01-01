#include "panel.h"
#include <ciel/string.h>
#include <ciel/widgets.h>

static const struct {
    const char *key, *title, *icon, *description;
} sections[SECTION_COUNT] = {
    [DISPLAY] = {"display", "Display", "monitor", "Change screen mode and power plan."},
    [APPEARANCE] = {"appearance", "Appearance", "palette", "Choose a background and theme."},
    [DEFAULTS] = {"defaults", "Defaults", "defaults", "Choose default apps and file associations."},
    [SOUNDS] = {"sounds", "Sounds", "sounds", "Adjust volume and mute audio output."},
    [MOUSE] = {"mouse", "Mouse", "mouse", "Adjust pointer speed."},
    [KEYBOARD] = {"keyboard", "Keyboard", "keys", "Select your keyboard layout."},
    [HARDWARE] = {"hardware", "Hardware", "computer", "View hardware and memory information."},
    [DRIVES] = {"drives", "Disks", "disk", "Manage devices, partitions and mount names."},
    [NETWORK] = {"network", "Network", "connections", "Configure IP, DNS and network connectivity."},
    [USERS] = {"users", "Users", "accounts", "View accounts and manage your password tip."},
    [DATETIME] = {"datetime", "Date & Time", "datetime", "View the system clock and uptime."},
    [ABOUT] = {"about", "About Ciel", "ciel", "View Ciel version and credits."},
    [SHORTCUTS] = {"shortcuts", "Icons", "desktop", "Show desktop icons and change how they open."},
    [TASKBAR] = {"taskbar", "Taskbar", "clock", "Choose launchers and notification icons."},
    [NOTICES] = {"notices", "Notices", "info", "Adjust notification time and hover tips."},
    [PRIVACY] = {"privacy", "Privacy", "lock", "Control document history in the Start menu."},
};

static ciel_widget_view_t view;
static const char *const groups[] = {"Desktop", "Hardware", "System", "Shell"};
enum { OPEN, CLOSE, LARGE, SMALL, HELP, CREDITS };
static const ciel_menu_item_t file_items[] = {
    {.label = "Open", .action = OPEN}, {.label = "Close", .action = CLOSE}
};
static ciel_menu_item_t view_items[] = {
    {.label = "Large icons", .action = LARGE, .checked = true},
    {.label = "Small icons", .action = SMALL}
};
static const ciel_menu_item_t help_items[] = {
    {.label = "Keyboard help", .action = HELP}, {.label = "About Ciel", .action = CREDITS}
};
static const ciel_menu_t menus[] = {
    CIEL_MENU("File", file_items), CIEL_MENU("View", view_items), CIEL_MENU("Help", help_items)
};
static int selected, last_click = -1;
static unsigned last_click_ms;
static bool small, help, closing;
static const char *error;

static int launch(int index)
{
    if (index == ABOUT || index == HARDWARE)
        return ciel_app_launch(index == ABOUT ? "org.ciel.about" : "org.ciel.sysinfo", NULL);
    if (index == DRIVES)
        return ciel_app_launch("org.ciel.diskman", NULL);
    return ciel_app_launch("org.ciel.control_panel", sections[index].key);
}

static void open_section(int index)
{
    selected = index;
    int result = launch(index);
    error = result < 0 ? ciel_launch_message(result) : NULL;
}

enum { BAR = CIEL_MENU_HEIGHT, COLUMNS = 4, ROWS = SECTION_COUNT / COLUMNS };

static int row_height(void)
{
    return ((int)view.height - 2 * BAR - 8) / ROWS;
}

static void damage_label(int index)
{
    int cell = ((int)view.width - 32) / COLUMNS, row = row_height();
    int size = small || row < 98 ? 32 : 48;
    int cx = 16 + cell * (index % COLUMNS) + cell / 2;
    int y = BAR + 8 + index / COLUMNS * row + 18 + (row - 48 - size) / 2;
    ciel_widget_invalidate(&view, cx - 52, y + size + 4, 104, 21);
}

static void paint(ciel_widget_view_t *v, ciel_canvas_t *c, void *context)
{
    (void)context;
    const ciel_gui_theme_t *t = &v->theme;
    int w = v->width, h = v->height, row = row_height();
    int cell = (w - 32) / COLUMNS;
    int size = small || row < 98 ? 32 : 48;
    ciel_canvas_fill(c, 0, 0, w, h, t->surface);
    for (int i = 0; i < ROWS; i++) {
        int y = BAR + 8 + i * row;
        if (c->ty >= y + row || c->ty + c->height <= y)
            continue;
        const font_t *saved = c->font;
        c->font = font_ui_bold();
        int line = 24 + (int)font_measure(c->font, groups[i], 64);
        ciel_canvas_text(c, 16, y, w - 32, groups[i], t->foreground);
        c->font = saved;
        ciel_canvas_fill(c, line, y + 8, w - line - 16, 1, t->border);
        ciel_canvas_fill(c, line, y + 9, w - line - 16, 1, t->background);
        int iy = y + 18 + (row - 24 - size - 24) / 2;
        for (int col = 0; col < COLUMNS; col++) {
            int index = i * COLUMNS + col;
            int cx = 16 + cell * col + cell / 2;
            if (cx + 52 <= c->tx || cx - 52 >= c->tx + c->width)
                continue;
            const char *label = sections[index].title;
            int lw = (int)font_measure(c->font, label, 64);
            ciel_canvas_icon(c, sections[index].icon, cx - size / 2, iy, size);
            if (selected == index)
                ciel_canvas_selection(c, (ciel_box_t){cx - lw / 2 - 6, iy + size + 4, lw + 12, 21});
            ciel_canvas_text(c, cx - lw / 2, iy + size + 6, lw + 2, label,
                             selected == index ? t->accent_text : t->foreground);
        }
    }
    ciel_canvas_gradient(c, 0, h - BAR, w, BAR, t->background, t->panel);
    ciel_canvas_fill(c, 0, h - BAR, w, 1, t->border);
    ciel_canvas_text(c, 10, h - BAR + 5, w - 24, error ? error :
                     sections[selected].description, error ? t->danger : t->foreground);
    if (help) {
        int x = (w - 322) / 2, y = (h - 158) / 2;
        ciel_canvas_fill(c, x, y, 322, 158, t->background);
        ciel_canvas_frame(c, x, y, 322, 158, t->border);
        ciel_canvas_gradient(c, x + 1, y + 1, 320, 24, t->accent, t->selection);
        ciel_canvas_text(c, x + 10, y + 5, 298, "Keyboard help", t->accent_text);
        ciel_canvas_text(c, x + 14, y + 39, 298, "Arrows: select    Enter: open", t->foreground);
        ciel_canvas_text(c, x + 14, y + 62, 298, "Ctrl+R: Display   Ctrl+D: Defaults", t->foreground);
        ciel_canvas_text(c, x + 14, y + 85, 298, "Esc: close the active window", t->foreground);
        ciel_canvas_button(c, x + 121, y + 117, 80, 26, "OK", true);
    }
}

static void menu_action(ciel_widget_view_t *v, unsigned action, void *context)
{
    (void)v;
    (void)context;
    switch (action) {
    case OPEN: open_section(selected); break;
    case CLOSE: closing = true; break;
    case LARGE:
    case SMALL:
        small = action == SMALL;
        view_items[0].checked = !small;
        view_items[1].checked = small;
        break;
    case CREDITS: open_section(ABOUT); break;
    case HELP: help = true; break;
    }
}

static bool handle(ciel_gui_event_t e)
{
    if (e.type == CIEL_GUI_CLOSE)
        return false;
    if (e.type == CIEL_GUI_CHILD_EXIT) {
        int status = 0;
        ciel_wait(e.code, &status);
        if (status) {
            error = "Could not open the window. Check free memory.";
            view.dirty = true;
        }
        return true;
    }
    bool click = e.type == CIEL_GUI_MOUSE && e.code == CIEL_GUI_MOUSE_LEFT;
    if (e.type == CIEL_GUI_BLUR || e.type == CIEL_GUI_KEY || (click && e.y < BAR))
        last_click = -1;
    if (!help && ciel_widget_event(&view, &e))
        return !closing;
    if (!click && e.type != CIEL_GUI_KEY)
        return true;
    int old = selected;
    if (error)
        view.dirty_footer = BAR;
    error = NULL;
    if (help) {
        help = false;
        view.dirty = true;
        return true;
    }
    if (click) {
        int dx = e.x - 16, dy = e.y - BAR - 8;
        int cell = ((int)view.width - 32) / COLUMNS, row = row_height();
        if (dx < 0 || dx >= COLUMNS * cell || dy < 0 || dy >= ROWS * row || dy % row < 17) {
            last_click = -1;
            return true;
        }
        int index = dy / row * COLUMNS + dx / cell;
        ciel_load_info_t clock;
        unsigned now = ciel_loadinfo(&clock) == 0 ? clock.uptime_ms : 0;
        if (index == last_click && now && now - last_click_ms < 450) {
            last_click = -1;
            open_section(index);
        } else {
            selected = last_click = index;
            last_click_ms = now;
        }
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
    if (selected != old) {
        damage_label(old);
        damage_label(selected);
    }
    if (selected != old || error)
        view.dirty_footer = BAR;
    return true;
}

int main(int argc, char **argv)
{
    if (argc == 2) {
        if (!strcmp(argv[1], "power"))
            return settings_dialog(POWER, "Power", "power");
        if (strlen(argv[1]) >= 5 && !memcmp(argv[1], "wifi:", 5))
            return wireless_dialog(argv[1]+5);
        for (int i = 0; i < SECTION_COUNT; i++) {
            if (strcmp(argv[1], sections[i].key))
                continue;
            if (i == HARDWARE || i == DRIVES || i == ABOUT)
                return launch(i) < 0;
            return settings_dialog(i, sections[i].title, sections[i].icon);
        }
        const char usage[] = "settings [display|power|appearance|defaults|sounds|mouse|keyboard|"
                             "hardware|drives|network|users|datetime|about|shortcuts|taskbar|notices|privacy]\n";
        ciel_write(2, usage, sizeof(usage) - 1);
        return 2;
    }
    bool roomy = ciel_widget_roomy();
    if (ciel_widget_open(&view, "Settings", roomy ? 500 : 448, roomy ? 548 : 428) < 0)
        return 1;
    view.on_paint = paint;
    view.on_action = menu_action;
    if (ciel_widget_menus(&view, menus, sizeof(menus) / sizeof(menus[0])) < 0)
        return 1;
    ciel_gui_event_t event;
    while (ciel_widget_pump(&view, &event) == 1) {
        if (!handle(event))
            break;
    }
    ciel_widget_close(&view);
    return 0;
}
