#include "internal.h"

#define DOUBLE_CLICK_MS 450

#define DESKTOP_MAX_ICONS 8
#define DESKTOP_CELL_W    86
#define DESKTOP_CELL_H    84

/* Desktop shortcuts: apps whose manifest says shortcut=1. */
static const app_entry_t *desktop_icons[DESKTOP_MAX_ICONS];
static size_t   desktop_icon_count;
static int      desktop_selected = -1;
static int      desktop_last_click = -1;
static uint64_t desktop_last_click_time;

/* Desktop icons */

static rect_t desktop_icon_rect(size_t index)
{
    rect_t space = wm_workspace();
    int rows = MAX(1, (space.h - 16) / DESKTOP_CELL_H);
    int col = (int)index / rows, row = (int)index % rows;
    return rect_make(10 + col * (DESKTOP_CELL_W + 6), 12 + row * DESKTOP_CELL_H,
                     DESKTOP_CELL_W, DESKTOP_CELL_H - 6);
}

size_t shell_build_desktop_icons(void)
{
    desktop_selected = desktop_last_click = -1;
    size_t count = 0;
    const app_entry_t *apps = catalog_entries(&count);
    desktop_icon_count = 0;
    if (preferences_shell() & CIEL_HIDE_ICONS)
        return 0;
    /* Keep a stable, task oriented order rather than the menu's. */
    static const char *const preferred[] = {
        APP_FILES, APP_TERMINAL, "org.ciel.editor", APP_TASKMGR,
        APP_SETTINGS,
    };
    for (size_t p = 0; p < ARRAY_SIZE(preferred); p++) {
        const app_entry_t *app = catalog_find(preferred[p]);
        if (app && app->shortcut && desktop_icon_count < DESKTOP_MAX_ICONS)
            desktop_icons[desktop_icon_count++] = app;
    }
    for (size_t i = 0; i < count && desktop_icon_count < DESKTOP_MAX_ICONS; i++) {
        bool listed = false;
        for (size_t j = 0; j < desktop_icon_count; j++)
            listed |= desktop_icons[j] == &apps[i];
        if (apps[i].shortcut && !listed)
            desktop_icons[desktop_icon_count++] = &apps[i];
    }
    return desktop_icon_count;
}

static void shadow_text(int x, int y, const char *text, size_t n)
{
    gfx_text_n(x + 1, y + 1, text, n, RGB(0x08, 0x0b, 0x12));
    gfx_text_n(x, y, text, n, RGB(0xf2, 0xf4, 0xf8));
}

/* Labels wrap once at a space, then truncate to the cell width. */
static void draw_desktop_label(rect_t cell, const char *name, bool selected)
{
    size_t max = (size_t)(cell.w - 4) / FONT_W;
    size_t length = strlen(name);
    size_t first = length, second_start = length;
    if (length > max) {
        first = max;
        for (size_t i = max; i > 0; i--)
            if (name[i] == ' ') {
                first = i;
                break;
            }
        second_start = name[first] == ' ' ? first + 1 : first;
    }
    size_t second = MIN(length - second_start, max);
    int lines = second ? 2 : 1;
    int y = cell.y + 46;
    if (selected) {
        int w = (int)MAX(first, second) * FONT_W + 10;
        int px = cell.x + (cell.w - w) / 2;
        int ph = lines * FONT_H + 3;
        gfx_gradient_v(px + 1, y - 1, w - 2, ph,
                       COLOR_SELECTION, COLOR_ACCENT_DARK);
        gfx_hline(px + 1, y - 2, w - 2, desktop_colors->frame);
        gfx_hline(px + 1, y - 1 + ph, w - 2, desktop_colors->frame);
        gfx_vline(px, y - 1, ph, desktop_colors->frame);
        gfx_vline(px + w - 1, y - 1, ph, desktop_colors->frame);
    }
    shadow_text(cell.x + (cell.w - (int)first * FONT_W) / 2, y, name, first);
    if (second)
        shadow_text(cell.x + (cell.w - (int)second * FONT_W) / 2, y + FONT_H,
                    name + second_start, second);
}

void shell_draw_desktop_icons(void)
{
    for (size_t i = 0; i < desktop_icon_count; i++) {
        rect_t cell = desktop_icon_rect(i);
        if (rect_empty(rect_intersect(cell, gfx_clip_current())))
            continue;
        bool selected = (int)i == desktop_selected;
        if (selected)
            gfx_blend_rect(cell.x + (cell.w - 46) / 2, cell.y + 1, 46, 44,
                           desktop_colors->bevel, 85);
        app_icon_draw(cell.x + (cell.w - 40) / 2, cell.y + 3, 40,
                      desktop_icons[i]);
        draw_desktop_label(cell, desktop_icons[i]->name, selected);
    }
}

int shell_desktop_icon_at(int x, int y)
{
    for (size_t i = 0; i < desktop_icon_count; i++)
        if (rect_contains(desktop_icon_rect(i), x, y))
            return (int)i;
    return -1;
}

void shell_desktop_select(int index)
{
    if (index == desktop_selected)
        return;
    if (desktop_selected >= 0)
        wm_expose_rect(desktop_icon_rect((size_t)desktop_selected));
    if (index >= 0)
        wm_expose_rect(desktop_icon_rect((size_t)index));
    desktop_selected = index;
}

void shell_handle_desktop_click(const mouse_event_t *ev)
{
    if (!ev->pressed)
        return;
    int icon = shell_desktop_icon_at(ev->x, ev->y);
    shell_desktop_select(icon);
    if (ev->pressed & MOUSE_RIGHT) {
        if (icon >= 0)
            shell_open_icon_menu(ev->x, ev->y, desktop_icons[icon]);
        else
            shell_open_desktop_menu(ev->x, ev->y);
        return;
    }
    if (!(ev->pressed & MOUSE_LEFT))
        return;
    uint64_t now = timer_ticks();
    if (icon >= 0 && ((preferences_shell() & CIEL_SINGLE_CLICK) ||
        (icon == desktop_last_click && now - desktop_last_click_time < DOUBLE_CLICK_MS))) {
        desktop_last_click = -1;
        shell_launch_program(desktop_icons[icon]);
        return;
    }
    desktop_last_click = icon;
    desktop_last_click_time = now;
}

bool shell_desktop_icon_key(const key_event_t *ev)
{
    /* With no window focused, Enter opens the selected desktop icon. */
    if (!wm_focused() && desktop_selected >= 0 && ev->code == KEY_ENTER) {
        shell_launch_program(desktop_icons[desktop_selected]);
        return true;
    }
    return false;
}

const app_entry_t *shell_desktop_icon(size_t index)
{
    return index < desktop_icon_count ? desktop_icons[index] : NULL;
}
