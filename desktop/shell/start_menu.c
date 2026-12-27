#include "internal.h"
#include <ciel/core/accounts.h>
#include <ciel/lib/printf.h>

#define MENU_WIDTH      160
#define MENU_SUBMENU_W  220
#define MENU_ITEM_H     24
#define MENU_CAT_H      24
#define MENU_HEADER_H   38
#define MENU_MAX_CATS   8
#define MENU_MAX_ROWS   24

typedef enum {
    ROW_APP = 0,
    ROW_CATEGORY,
    ROW_SEPARATOR,
    ROW_TASKMGR,
    ROW_RESTART,
    ROW_SHUTDOWN,
} menu_row_kind_t;

typedef struct {
    const char *name;
    icon_t      icon;
} menu_category_t;

typedef struct {
    menu_row_kind_t   kind;
    size_t            cat; /* ROW_CATEGORY: index into menu_cats */
    const app_entry_t *app; /* ROW_APP: the application          */
} menu_row_t;

static menu_category_t menu_cats[MENU_MAX_CATS];
static size_t          menu_cat_count;
static menu_row_t      menu_rows[MENU_MAX_ROWS];
static size_t          menu_row_count;

static bool   menu_open;
static int    menu_index;
static int    menu_app_index = -1;

/* Start menu */

static void menu_rebuild_rows(void);

/* Group the registered applications into categories, in first-seen order,
 * and select the first category so its submenu is immediately visible. */
size_t shell_build_menu(void)
{
    menu_open = false;
    menu_index = 0;
    menu_app_index = -1;
    size_t             app_count = 0;
    const app_entry_t *apps      = catalog_entries(&app_count);

    menu_cat_count = 0;
    for (size_t i = 0; i < app_count; i++) {
        if (!apps[i].exec)
            continue;
        const char *name = apps[i].category ? apps[i].category : "Other";
        size_t      c;
        for (c = 0; c < menu_cat_count; c++)
            if (strcmp(menu_cats[c].name, name) == 0)
                break;
        if (c < menu_cat_count || menu_cat_count >= MENU_MAX_CATS)
            continue;
        menu_cats[menu_cat_count] =
            (menu_category_t){ name, ICON_MENU_FOLDER };
        menu_cat_count++;
    }
    menu_rebuild_rows();
    return menu_cat_count;
}

/* The n-th application registered under category `cat`, or SIZE_MAX. */
static size_t cat_app_at(size_t cat, size_t n)
{
    size_t             app_count = 0;
    const app_entry_t *apps      = catalog_entries(&app_count);
    const char        *name      = menu_cats[cat].name;

    for (size_t i = 0; i < app_count; i++) {
        if (!apps[i].exec)
            continue;
        const char *app_cat = apps[i].category ? apps[i].category : "Other";
        if (strcmp(app_cat, name) == 0 && n-- == 0)
            return i;
    }
    return SIZE_MAX;
}

/* Rebuild the flat list of visible rows: the categories, then the system
 * actions at the bottom. Applications are drawn in the right-hand submenu
 * instead of being inserted into this list. */
static void menu_rebuild_rows(void)
{
    menu_row_count = 0;
    for (size_t c = 0; c < menu_cat_count; c++) {
        menu_rows[menu_row_count++] = (menu_row_t){ ROW_CATEGORY, c, NULL };
    }
    menu_rows[menu_row_count++] = (menu_row_t){ ROW_SEPARATOR, 0, NULL };
    if (catalog_find(APP_TASKMGR))
        menu_rows[menu_row_count++] = (menu_row_t){ ROW_TASKMGR, 0, NULL };
    menu_rows[menu_row_count++] = (menu_row_t){ ROW_RESTART, 0, NULL };
    menu_rows[menu_row_count++] = (menu_row_t){ ROW_SHUTDOWN, 0, NULL };
}

static int menu_row_height(const menu_row_t *row)
{
    switch (row->kind) {
    case ROW_CATEGORY:
        return MENU_CAT_H;
    case ROW_SEPARATOR:
        return 9;
    default:
        return MENU_ITEM_H;
    }
}

static int menu_height(void)
{
    int height = MENU_HEADER_H + 8;
    for (size_t i = 0; i < menu_row_count; i++)
        height += menu_row_height(&menu_rows[i]);
    int app_count = 0;
    for (size_t c = 0; c < menu_cat_count; c++) {
        int count = 0;
        for (size_t n = 0; cat_app_at(c, n) != SIZE_MAX; n++)
            count++;
        if (count > app_count)
            app_count = count;
    }
    int submenu_height = MENU_HEADER_H + 6 + app_count * MENU_ITEM_H + 8;
    if (submenu_height > height)
        height = submenu_height;
    return height + 6;
}

static rect_t menu_rect(void)
{
    int h = menu_height();
    return rect_make(4, gfx_height() - TASKBAR_HEIGHT - h,
                     MENU_WIDTH + MENU_SUBMENU_W, h);
}

/* The menu frame is kept exact so dismissing it repaints only its bounds. */
rect_t shell_menu_frame_rect(void)
{
    return menu_rect();
}

static rect_t menu_item_rect(size_t index)
{
    rect_t r = menu_rect();
    int    y = r.y + MENU_HEADER_H + 6;
    for (size_t i = 0; i < index && i < menu_row_count; i++)
        y += menu_row_height(&menu_rows[i]);
    return rect_make(r.x + 4, y, MENU_WIDTH - 8,
                     menu_row_height(&menu_rows[index]));
}

static rect_t menu_app_rect(size_t index)
{
    rect_t r = menu_rect();
    return rect_make(r.x + MENU_WIDTH + 4,
                     r.y + MENU_HEADER_H + 6 + (int)index * MENU_ITEM_H,
                     MENU_SUBMENU_W - 8, MENU_ITEM_H);
}

static void draw_menu_row(size_t i, rect_t item, bool selected)
{
    const menu_row_t *row = &menu_rows[i];

    if (row->kind == ROW_CATEGORY) {
        if (selected) {
            gfx_gradient_v(item.x, item.y, item.w, item.h,
                           RGB(0x55, 0x85, 0xdb), RGB(0x3a, 0x67, 0xbe));
            gfx_rect(item.x, item.y, item.w, item.h, RGB(0x2f, 0x55, 0xa0));
        }
        widget_icon(item.x + 8, item.y + (item.h - 16) / 2, 16,
                    menu_cats[row->cat].icon);
        gfx_char(item.x + item.w - 16, item.y + (item.h - FONT_H) / 2,
                 '\x10', selected ? RGB(0xff, 0xff, 0xff) : COLOR_ACCENT);
        gfx_text(item.x + 34, item.y + (item.h - FONT_H) / 2,
                 menu_cats[row->cat].name,
                 selected ? RGB(0xff, 0xff, 0xff) : COLOR_TEXT);
        return;
    }

    const char *label;
    bool        indented = row->kind == ROW_APP;

    if (selected) {
        gfx_gradient_v(item.x, item.y, item.w, item.h,
                       RGB(0x55, 0x85, 0xdb), RGB(0x3a, 0x67, 0xbe));
        gfx_rect(item.x, item.y, item.w, item.h, RGB(0x2f, 0x55, 0xa0));
    }
    int ix = item.x + (indented ? 24 : 8);
    int tx = item.x + (indented ? 50 : 34);
    if (row->kind == ROW_APP) {
        label = row->app->name;
        app_icon_draw(ix, item.y + (item.h - 16) / 2, 16, row->app);
    } else {
        icon_t icon = row->kind == ROW_TASKMGR ? ICON_TASKMGR :
                      row->kind == ROW_RESTART ? ICON_RESTART : ICON_POWER;
        label = row->kind == ROW_TASKMGR ? "Task Manager" :
                row->kind == ROW_RESTART ? "Restart" : "Shut Down";
        widget_icon(ix, item.y + (item.h - 16) / 2, 16, icon);
    }
    gfx_text(tx, item.y + (item.h - FONT_H) / 2, label,
             selected ? RGB(0xff, 0xff, 0xff) : COLOR_TEXT);
}

static void draw_menu_submenu(void)
{
    if (menu_index < 0 || menu_index >= (int)menu_row_count ||
        menu_rows[menu_index].kind != ROW_CATEGORY)
        return;

    size_t cat = menu_rows[menu_index].cat;
    size_t app_count = 0;
    const app_entry_t *apps = catalog_entries(&app_count);
    size_t n = 0;
    for (;;) {
        size_t app_i = cat_app_at(cat, n);
        if (app_i == SIZE_MAX)
            break;
        rect_t item = menu_app_rect(n);
        const app_entry_t *app = &apps[app_i];
        bool selected = (int)n == menu_app_index;
        if (selected) {
            gfx_gradient_v(item.x, item.y, item.w, item.h,
                           RGB(0x55, 0x85, 0xdb), RGB(0x3a, 0x67, 0xbe));
            gfx_rect(item.x, item.y, item.w, item.h, RGB(0x2f, 0x55, 0xa0));
        }
        app_icon_draw(item.x + 8, item.y + (item.h - 16) / 2, 16, app);
        gfx_text(item.x + 34, item.y + (item.h - FONT_H) / 2, app->name,
                 selected ? RGB(0xff, 0xff, 0xff) : COLOR_TEXT);
        n++;
    }
}

void shell_draw_menu(void)
{
    if (!menu_open)
        return;

    rect_t r = menu_rect();
    gfx_clip_reset();

    gfx_clip_push(r);
    widget_panel(r, RGB(0xe8, 0xef, 0xf8), RGB(0x3b, 0x5c, 0x98));
    gfx_fill_rect(r.x + MENU_WIDTH + 1, r.y + MENU_HEADER_H,
                  MENU_SUBMENU_W - 3, r.h - MENU_HEADER_H - 2,
                  RGB(0xff, 0xff, 0xff));
    gfx_gradient_v(r.x + 1, r.y + 1, r.w - 2, MENU_HEADER_H - 1,
                   RGB(0x74, 0x95, 0xc9), RGB(0x43, 0x63, 0x9d));
    gfx_hline(r.x + 1, r.y + 1, r.w - 2, RGB(0xa8, 0xc3, 0xe8));
    gfx_hline(r.x + 1, r.y + MENU_HEADER_H - 1, r.w - 2,
              RGB(0x2e, 0x4b, 0x80));
    widget_icon(r.x + 8, r.y + 3, 32, ICON_USER);
    gfx_text(r.x + 48, r.y + 4, account_current()->display_name,
             RGB(0xff, 0xff, 0xff));
    gfx_text(r.x + 48, r.y + 19, CIEL_NAME " " CIEL_VERSION,
             RGB(0xd2, 0xe2, 0xf8));
    gfx_vline(r.x + MENU_WIDTH, r.y + MENU_HEADER_H,
              r.h - MENU_HEADER_H - 2, RGB(0xb8, 0xc8, 0xde));

    for (size_t i = 0; i < menu_row_count; i++) {
        rect_t item = menu_item_rect(i);
        if (menu_rows[i].kind == ROW_SEPARATOR) {
            gfx_hline(item.x + 6, item.y + 4, item.w - 12,
                      RGB(0xb4, 0xc4, 0xdc));
            gfx_hline(item.x + 6, item.y + 5, item.w - 12,
                      RGB(0xf8, 0xfa, 0xff));
            continue;
        }
        draw_menu_row(i, item, (int)i == menu_index);
    }
    draw_menu_submenu();

    gfx_clip_pop();
    shell_damage.menu = false;
}

void shell_menu_toggle(void)
{
    menu_open = !menu_open;
    if (menu_open) {
        shell_popup_close();
        shell_tooltip_hide();
        menu_index = 0;
        menu_app_index = -1;
        shell_damage.menu = true;
    } else {
        wm_expose_rect(shell_menu_frame_rect());
    }
    shell_damage.taskbar = true;
}

static void menu_move(int delta)
{
    if (menu_row_count == 0)
        return;
    int index = menu_index;
    for (int guard = 0; guard < (int)menu_row_count * 2; guard++) {
        index += delta;
        if (index < 0)
            index = (int)menu_row_count - 1;
        if (index >= (int)menu_row_count)
            index = 0;
        if (menu_rows[index].kind != ROW_SEPARATOR)
            break;
    }
    menu_index = index;
    menu_app_index = -1;
    shell_damage.menu = true;
}

static int menu_app_count(size_t cat)
{
    int count = 0;
    for (size_t n = 0; cat_app_at(cat, n) != SIZE_MAX; n++)
        count++;
    return count;
}

static void menu_move_app(int delta)
{
    if (menu_index < 0 || menu_index >= (int)menu_row_count ||
        menu_rows[menu_index].kind != ROW_CATEGORY)
        return;
    int count = menu_app_count(menu_rows[menu_index].cat);
    if (count == 0)
        return;
    int index = menu_app_index + delta;
    if (index < 0)
        index = count - 1;
    if (index >= count)
        index = 0;
    menu_app_index = index;
    shell_damage.menu = true;
}

static void menu_close_and_launch(const app_entry_t *app)
{
    menu_open = false;
    wm_expose_rect(shell_menu_frame_rect());
    shell_damage.taskbar = true;
    shell_launch_program(app);
}

static void menu_activate(size_t index)
{
    if (index >= menu_row_count)
        return;
    menu_row_t *row = &menu_rows[index];

    switch (row->kind) {
    case ROW_APP:
        menu_close_and_launch(row->app);
        break;
    case ROW_CATEGORY:
        menu_app_index = 0;
        shell_damage.menu = true;
        break;
    case ROW_TASKMGR:
        menu_close_and_launch(catalog_find(APP_TASKMGR));
        break;
    case ROW_RESTART:
        desktop_shutdown(true);
        break;
    case ROW_SHUTDOWN:
        desktop_shutdown(false);
        break;
    case ROW_SEPARATOR:
        break;
    }
}

bool shell_menu_key(const key_event_t *ev)
{
    /* Start menu navigation swallows keys while it is open. */
    if (menu_open) {
        switch (ev->code) {
        case KEY_ESCAPE:
            shell_menu_toggle();
            return true;
        case KEY_UP:
            if (menu_app_index >= 0)
                menu_move_app(-1);
            else
                menu_move(-1);
            return true;
        case KEY_DOWN:
            if (menu_app_index >= 0)
                menu_move_app(1);
            else
                menu_move(1);
            return true;
        case KEY_ENTER:
            if (menu_app_index >= 0 &&
                menu_rows[menu_index].kind == ROW_CATEGORY) {
                size_t app_count = 0;
                const app_entry_t *apps = catalog_entries(&app_count);
                size_t app_i = cat_app_at(menu_rows[menu_index].cat,
                                          (size_t)menu_app_index);
                if (app_i != SIZE_MAX)
                    menu_close_and_launch(&apps[app_i]);
            } else {
                menu_activate((size_t)menu_index);
            }
            return true;
        case KEY_RIGHT:
            if (menu_index >= 0 && menu_index < (int)menu_row_count &&
                menu_rows[menu_index].kind == ROW_CATEGORY)
                menu_app_index = menu_app_count(menu_rows[menu_index].cat) ? 0 : -1;
            shell_damage.menu = true;
            return true;
        case KEY_LEFT:
            menu_app_index = -1;
            shell_damage.menu = true;
            return true;
        default:
            break;
        }
    }
    return false;
}

bool shell_menu_mouse(const mouse_event_t *ev)
{
    if (menu_open) {
        rect_t r = menu_rect();
        if (rect_contains(r, ev->x, ev->y)) {
            if (ev->x >= r.x + MENU_WIDTH) {
                for (size_t n = 0;; n++) {
                    size_t app_i = cat_app_at(menu_rows[menu_index].cat, n);
                    if (app_i == SIZE_MAX)
                        break;
                    if (!rect_contains(menu_app_rect(n), ev->x, ev->y))
                        continue;
                    if ((int)n != menu_app_index) {
                        menu_app_index = (int)n;
                        shell_damage.menu = true;
                    }
                    if (ev->pressed & MOUSE_LEFT) {
                        size_t app_count = 0;
                        const app_entry_t *apps = catalog_entries(&app_count);
                        menu_close_and_launch(&apps[app_i]);
                    }
                    return true;
                }
                return true;
            }
            for (size_t i = 0; i < menu_row_count; i++) {
                if (menu_rows[i].kind == ROW_SEPARATOR)
                    continue;
                if (rect_contains(menu_item_rect(i), ev->x, ev->y)) {
                    if ((int)i != menu_index) {
                        menu_index = (int)i;
                        menu_app_index = -1;
                        shell_damage.menu = true;
                    }
                    if ((ev->pressed & MOUSE_LEFT) &&
                        menu_rows[i].kind != ROW_CATEGORY)
                        menu_activate(i);
                    return true;
                }
            }
            return true;
        }
        if (ev->pressed) {
            /* A click outside an open menu just dismisses it; clicking the
             * Start button is the toggle itself. */
            shell_menu_toggle();
            if (rect_contains(shell_start_button_rect(), ev->x, ev->y))
                return true;
        }
    }
    return false;
}

bool shell_menu_visible(void)
{
    return menu_open;
}
