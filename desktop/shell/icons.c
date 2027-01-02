#include "internal.h"
#include <ciel/fs/path.h>
#include <ciel/mm/heap.h>
#include <uapi/ciel/file_icons.h>
#include <uapi/ciel/file_menu.h>

#define DOUBLE_CLICK_MS 450

#define DESKTOP_CELL_W    86
#define DESKTOP_CELL_H    84

typedef struct {
    char name[FS_NAME_MAX];
    const char *icon;
    bool link, broken, file, selected;
    int col, row;
} desktop_item_t;

#define MAX_CUSTOM_POS 32
typedef struct {
    char name[FS_NAME_MAX];
    int col, row;
} icon_pos_t;

static desktop_item_t *desktop_icons;
static size_t desktop_icon_count, capacity, page, page_size;
static bool more;
static uint32_t namespace_version;
static uint64_t next_refresh;
static int      desktop_selected = -1;
static int      desktop_last_click = -1;
static uint64_t desktop_last_click_time;
static icon_pos_t custom_pos[MAX_CUSTOM_POS];
static size_t     custom_pos_count;
static bool       rubber_active;
static int        rubber_x0, rubber_y0, rubber_x1, rubber_y1;

/* Desktop icons */

static rect_t grid_cell_rect(int col, int row)
{
    return rect_make(10 + col * (DESKTOP_CELL_W + 6), 12 + row * DESKTOP_CELL_H,
                     DESKTOP_CELL_W, DESKTOP_CELL_H - 6);
}

static bool find_custom_pos(const char *name, int *col, int *row)
{
    for (size_t i = 0; i < custom_pos_count; i++) {
        if (!strcmp(custom_pos[i].name, name)) {
            *col = custom_pos[i].col;
            *row = custom_pos[i].row;
            return true;
        }
    }
    return false;
}

static void save_custom_pos(const char *name, int col, int row)
{
    for (size_t i = 0; i < custom_pos_count; i++) {
        if (!strcmp(custom_pos[i].name, name)) {
            custom_pos[i].col = col;
            custom_pos[i].row = row;
            return;
        }
    }
    if (custom_pos_count < MAX_CUSTOM_POS) {
        strlcpy(custom_pos[custom_pos_count].name, name, sizeof(custom_pos[0].name));
        custom_pos[custom_pos_count].col = col;
        custom_pos[custom_pos_count].row = row;
        custom_pos_count++;
    }
}

static rect_t desktop_icon_rect(size_t index)
{
    if (index < desktop_icon_count && desktop_icons[index].col >= 0 && desktop_icons[index].row >= 0)
        return grid_cell_rect(desktop_icons[index].col, desktop_icons[index].row);
    rect_t space = wm_workspace();
    int rows = MAX(1, (space.h - 16) / DESKTOP_CELL_H);
    int col = (int)index / rows, row = (int)index % rows;
    return grid_cell_rect(col, row);
}

static rect_t rubber_rect(void)
{
    int x0 = MIN(rubber_x0, rubber_x1), y0 = MIN(rubber_y0, rubber_y1);
    int x1 = MAX(rubber_x0, rubber_x1), y1 = MAX(rubber_y0, rubber_y1);
    return rect_make(x0, y0, x1 - x0 + 1, y1 - y0 + 1);
}

static const char *item_icon(const fs_node_t *node)
{
    if (node->type == FS_DIR) {
        const app_entry_t *app = path_has_suffix(node->name, ".app") ? catalog_owner(node) : NULL;
        if (app && !strcmp(path_basename(app->bundle), node->name))
            return app->icon_name;
        return "folder";
    }
    for (unsigned i = 0; i < ARRAY_SIZE(ciel_file_icons); i++)
        if (path_has_suffix(node->name, ciel_file_icons[i].suffix))
            return ciel_file_icons[i].icon;
    return "file";
}

static size_t visible_slots(void)
{
    rect_t space = wm_workspace();
    return MAX(1, (space.h - 16) / DESKTOP_CELL_H) *
           MAX(1, (space.w - 4) / (DESKTOP_CELL_W + 6));
}

static bool load_page(void)
{
    namespace_version = fs_namespace_generation();
    page_size = visible_slots();
    more = false;
    bool changed = false;
    size_t count = 0, skip = page * page_size;
    fs_node_t *dir;
    if (!(preferences_shell() & CIEL_HIDE_ICONS) &&
        !fs_resolve(fs_root(), known_path(CIEL_PATH_DESKTOP), &dir) && dir->type == FS_DIR) {
        fs_iter_t it = {0};
        for (fs_node_t *n; (n = fs_next(dir, &it)); ) {
            if (n->name[0] == '.')
                continue;
            if (skip) {
                skip--;
                continue;
            }
            if (count == page_size) {
                more = true;
                break;
            }
            if (count == capacity) {
                desktop_item_t *items = krealloc(desktop_icons, (count + 8) * sizeof(*items));
                if (!items)
                    break;
                desktop_icons = items;
                capacity += 8;
            }
            desktop_item_t item = {.link = n->type == FS_SYMLINK, .col = -1, .row = -1};
            strlcpy(item.name, n->name, sizeof(item.name));
            /* fs_next lends a transient entry, not a catalog bundle node. */
            if (item.link || (n->type == FS_DIR && path_has_suffix(n->name, ".app")))
                item.broken = fs_walk(dir, item.name, true, &n) != FS_OK;
            item.icon = item.broken ? "warning" : item_icon(n);
            item.file = !item.broken && n->type == FS_FILE;
            rect_t space = wm_workspace();
            int rows = MAX(1, (space.h - 16) / DESKTOP_CELL_H);
            int cols = MAX(1, (space.w - 4) / (DESKTOP_CELL_W + 6));
            int cc = -1, cr = -1;
            if (find_custom_pos(item.name, &cc, &cr) && cc >= 0 && cc < cols && cr >= 0 && cr < rows) {
                item.col = cc;
                item.row = cr;
            } else {
                item.col = (int)count / rows;
                item.row = (int)count % rows;
            }
            desktop_item_t *old = &desktop_icons[count];
            if (count >= desktop_icon_count || old->icon != item.icon || old->link != item.link ||
                old->broken != item.broken || old->file != item.file ||
                old->col != item.col || old->row != item.row || strcmp(old->name, item.name))
                changed = true;
            item.selected = (count < desktop_icon_count && !strcmp(old->name, item.name)) ? old->selected : false;
            *old = item;
            count++;
        }
    }
    if (!count && page) {
        page = 0;
        return load_page();
    }
    changed |= desktop_icon_count != count;
    desktop_icon_count = count;
    if (changed)
        desktop_selected = desktop_last_click = -1;
    return changed;
}

size_t shell_build_desktop_icons(void)
{
    desktop_selected = desktop_last_click = -1;
    desktop_icon_count = page = 0;
    load_page();
    return desktop_icon_count;
}

void shell_icons_tick(void)
{
    if (page_size == visible_slots() &&
        (namespace_version == fs_namespace_generation() || timer_ticks() < next_refresh))
        return;
    next_refresh = timer_ticks() + 150;
    if (load_page()) {
        shell_tooltip_hide();
        shell_popup_close();
        wm_expose_rect(wm_workspace());
    }
}

static void switch_page(bool forward)
{
    if (forward ? !more : !page)
        return;
    page = forward ? page + 1 : page - 1;
    desktop_selected = desktop_last_click = -1;
    shell_tooltip_hide();
    load_page();
    wm_expose_rect(wm_workspace());
}

static void shadow_text(int x, int y, const char *text, size_t n)
{
    gfx_text_n_alpha(x + 1, y + 1, text, n, RGB(0x06, 0x09, 0x10), 175);
    gfx_text_n_alpha(x, y + 1, text, n, RGB(0x06, 0x09, 0x10), 95);
    gfx_text_n(x, y, text, n, RGB(0xf6, 0xf8, 0xfc));
}

static size_t fit_prefix(const char *s, size_t len, int max_w)
{
    size_t n = 0;
    while (n < len && gfx_text_width_n(s, n + 1) <= max_w)
        n++;
    return n;
}

/* Labels wrap once at a space, then truncate to the cell width. */
static void draw_desktop_label(rect_t cell, const char *name, bool selected)
{
    int max_w = cell.w - 4;
    size_t length = strlen(name);
    size_t first = fit_prefix(name, length, max_w);
    size_t second_start = length;
    if (first < length) {
        size_t brk = first;
        while (brk > 0 && name[brk] != ' ')
            brk--;
        if (brk > 0)
            first = brk;
        second_start = name[first] == ' ' ? first + 1 : first;
    }
    size_t second = fit_prefix(name + second_start, length - second_start, max_w);
    int w1 = gfx_text_width_n(name, first);
    int w2 = second ? gfx_text_width_n(name + second_start, second) : 0;
    int lines = second ? 2 : 1;
    int y = cell.y + 46;
    if (selected) {
        int w = MAX(w1, w2) + 10;
        int px = cell.x + (cell.w - w) / 2;
        int ph = lines * FONT_H + 3;
        gfx_gradient_v(px + 1, y - 1, w - 2, ph,
                       COLOR_SELECTION, COLOR_ACCENT_DARK);
        gfx_hline(px + 1, y - 2, w - 2, desktop_colors->frame);
        gfx_hline(px + 1, y - 1 + ph, w - 2, desktop_colors->frame);
        gfx_vline(px, y - 1, ph, desktop_colors->frame);
        gfx_vline(px + w - 1, y - 1, ph, desktop_colors->frame);
    }
    shadow_text(cell.x + (cell.w - w1) / 2, y, name, first);
    if (second)
        shadow_text(cell.x + (cell.w - w2) / 2, y + FONT_H,
                    name + second_start, second);
}

void shell_draw_desktop_icons(void)
{
    for (size_t i = 0; i < desktop_icon_count; i++) {
        rect_t cell = desktop_icon_rect(i);
        if (rect_empty(rect_intersect(cell, gfx_clip_current())))
            continue;
        bool selected = (int)i == desktop_selected || desktop_icons[i].selected;
        if (selected)
            gfx_blend_rect(cell.x + (cell.w - 46) / 2, cell.y + 1, 46, 44,
                           desktop_colors->bevel, 85);
        const desktop_item_t *item = desktop_icons + i;
        int x = cell.x + (cell.w - 40) / 2, y = cell.y + 3;
        if (!widget_icon_name(x, y, 40, item->icon))
            widget_icon(x, y, 40, ICON_APP);
        if (item->link) {
            int bx = x - 1, by = y + 29;
            gfx_blend_rect(bx + 1, by + 1, 13, 13, RGB(0x06, 0x09, 0x10), 65);
            gfx_fill_rect(bx + 1, by + 1, 11, 11, COLOR_PANEL_LIGHT);
            gfx_rect(bx, by, 13, 13, desktop_colors->frame);
            color_t ink = item->broken ? desktop_colors->ui.danger : COLOR_ACCENT_DARK;
            for (int j = 0; j < 7; j++)
                gfx_fill_rect(bx + 3 + ciel_link_arrow[j][0], by + 3 + j,
                              ciel_link_arrow[j][1], 1, ink);
        }
        draw_desktop_label(cell, item->name, selected);
    }
    if (rubber_active) {
        rect_t r = rubber_rect();
        if (r.w > 2 && r.h > 2) {
            gfx_blend_rect(r.x + 1, r.y + 1, r.w - 2, r.h - 2, COLOR_ACCENT, 55);
            gfx_rect(r.x, r.y, r.w, r.h, COLOR_ACCENT);
        }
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
    for (size_t i = 0; i < desktop_icon_count; i++) {
        bool want = (int)i == index;
        if (desktop_icons[i].selected != want) {
            desktop_icons[i].selected = want;
            wm_expose_rect(desktop_icon_rect(i));
        }
    }
    if (index == desktop_selected)
        return;
    if (desktop_selected >= 0 && (size_t)desktop_selected < desktop_icon_count)
        wm_expose_rect(desktop_icon_rect((size_t)desktop_selected));
    if (index >= 0 && (size_t)index < desktop_icon_count)
        wm_expose_rect(desktop_icon_rect((size_t)index));
    desktop_selected = index;
}

static void trash_selected_icons(void)
{
    char trash_dir[FS_PATH_MAX];
    const char *home = known_path(CIEL_PATH_HOME);
    const char *desktop = known_path(CIEL_PATH_DESKTOP);
    if (!home || !*home || !desktop || !*desktop)
        return;
    path_join(home, ".trash", trash_dir, sizeof(trash_dir));
    fs_node_t *tdir = NULL, *ddir = NULL;
    if (fs_resolve(fs_root(), desktop, &ddir) || ddir->type != FS_DIR)
        return;
    if (fs_resolve(fs_root(), trash_dir, &tdir) && fs_mkdir_p(fs_root(), trash_dir, &tdir))
        return;

    size_t moved = 0;
    for (size_t i = 0; i < desktop_icon_count; i++) {
        if ((int)i != desktop_selected && !desktop_icons[i].selected)
            continue;
        char src_path[FS_PATH_MAX], dst_path[FS_PATH_MAX];
        char dst_name[FS_NAME_MAX];
        path_join(desktop, desktop_icons[i].name, src_path, sizeof(src_path));
        strlcpy(dst_name, desktop_icons[i].name, sizeof(dst_name));
        fs_node_t *existing = NULL;
        if (!fs_lookup(tdir, dst_name, &existing)) {
            char alt[FS_NAME_MAX];
            size_t len = strlen(dst_name);
            size_t keep = len < sizeof(alt) - 5 ? len : sizeof(alt) - 5;
            memcpy(alt, dst_name, keep);
            alt[keep] = '_';
            alt[keep + 1] = '1';
            alt[keep + 2] = '\0';
            strlcpy(dst_name, alt, sizeof(dst_name));
        }
        path_join(trash_dir, dst_name, dst_path, sizeof(dst_path));
        if (!fs_move(fs_root(), src_path, dst_path))
            moved++;
    }
    if (moved) {
        shell_build_desktop_icons();
        wm_expose_rect(wm_workspace());
        desktop_notify(moved == 1 ? "Moved 1 item to Trash" : "Moved %u items to Trash",
                       (unsigned)moved);
    }
}

void shell_open_selected(void)
{
    if (desktop_selected < 0 || (size_t)desktop_selected >= desktop_icon_count)
        return;
    char path[FS_PATH_MAX];
    path_join(known_path(CIEL_PATH_DESKTOP), desktop_icons[desktop_selected].name, path, sizeof(path));
    fs_node_t *node;
    fs_result_t r = fs_walk(fs_root(), path, true, &node);
    if (r)
        desktop_notify("%s", r == FS_ERR_LOOP ? "Symbolic link cycle" : fs_strerror(r));
    else if (node->type == FS_FILE)
        shell_file_action(CIEL_FM_OPEN, desktop_icons[desktop_selected].name);
    else
        shell_open_path(path);
}

bool shell_drop_folder(int x, int y, char *path)
{
    int icon = shell_desktop_icon_at(x, y);
    const char *desktop = known_path(CIEL_PATH_DESKTOP);
    if (icon < 0)
        return strlcpy(path, desktop, FS_PATH_MAX) < FS_PATH_MAX;
    path_join(desktop, desktop_icons[icon].name, path, FS_PATH_MAX);
    fs_node_t *node;
    return !fs_walk(fs_root(), path, false, &node) && node->type == FS_DIR;
}

void shell_icon_release(int x, int y, bool moved)
{
    if (moved) {
        desktop_last_click = -1;
        /* Reposition desktop icon on the desktop grid when dropped on empty space. */
        if (desktop_selected >= 0 && (size_t)desktop_selected < desktop_icon_count &&
            rect_contains(wm_workspace(), x, y) && shell_desktop_icon_at(x, y) < 0) {
            rect_t space = wm_workspace();
            int cols = MAX(1, (space.w - 4) / (DESKTOP_CELL_W + 6));
            int rows = MAX(1, (space.h - 16) / DESKTOP_CELL_H);
            int col = CLAMP((x - 10) / (DESKTOP_CELL_W + 6), 0, cols - 1);
            int row = CLAMP((y - 12) / DESKTOP_CELL_H, 0, rows - 1);
            bool occupied = false;
            for (size_t i = 0; i < desktop_icon_count; i++)
                if ((int)i != desktop_selected &&
                    desktop_icons[i].col == col && desktop_icons[i].row == row)
                    occupied = true;
            if (!occupied) {
                wm_expose_rect(desktop_icon_rect((size_t)desktop_selected));
                desktop_icons[desktop_selected].col = col;
                desktop_icons[desktop_selected].row = row;
                save_custom_pos(desktop_icons[desktop_selected].name, col, row);
                wm_expose_rect(desktop_icon_rect((size_t)desktop_selected));
            }
        }
    } else if ((preferences_shell() & CIEL_SINGLE_CLICK) && desktop_selected >= 0 &&
               shell_desktop_icon_at(x, y) == desktop_selected)
        shell_open_selected();
}

void shell_handle_desktop_click(const mouse_event_t *ev)
{
    if (ev->wheel)
        switch_page(ev->wheel < 0);
    if (rubber_active) {
        rect_t prev = rubber_rect();
        rubber_x1 = ev->x;
        rubber_y1 = ev->y;
        rect_t cur = rubber_rect();
        if (ev->released & MOUSE_LEFT) {
            rubber_active = false;
            wm_expose_rect(prev);
            wm_expose_rect(cur);
            return;
        }
        if (ev->moved) {
            desktop_selected = -1;
            for (size_t i = 0; i < desktop_icon_count; i++) {
                bool hit = !rect_empty(rect_intersect(cur, desktop_icon_rect(i)));
                if (desktop_icons[i].selected != hit) {
                    desktop_icons[i].selected = hit;
                    wm_expose_rect(desktop_icon_rect(i));
                }
                if (hit && desktop_selected < 0)
                    desktop_selected = (int)i;
            }
            wm_expose_rect(prev);
            wm_expose_rect(cur);
        }
        return;
    }
    if (!ev->pressed)
        return;
    int icon = shell_desktop_icon_at(ev->x, ev->y);
    if (icon < 0 && (ev->pressed & MOUSE_LEFT)) {
        shell_desktop_select(-1);
        rubber_active = true;
        rubber_x0 = rubber_x1 = ev->x;
        rubber_y0 = rubber_y1 = ev->y;
        return;
    }
    if (icon >= 0 && (ev->pressed & MOUSE_RIGHT) && desktop_icons[icon].selected) {
        desktop_selected = icon;
    } else {
        shell_desktop_select(icon);
    }
    if (ev->pressed & MOUSE_RIGHT) {
        if (icon >= 0)
            shell_open_icon_menu(ev->x, ev->y, desktop_icons[icon].name, desktop_icons[icon].file);
        else
            shell_open_desktop_menu(ev->x, ev->y);
        return;
    }
    if (!(ev->pressed & MOUSE_LEFT))
        return;
    uint64_t now = timer_ticks();
    if (icon >= 0 && !(preferences_shell() & CIEL_SINGLE_CLICK) &&
        icon == desktop_last_click && now - desktop_last_click_time < DOUBLE_CLICK_MS) {
        desktop_last_click = -1;
        shell_open_selected();
        return;
    }
    desktop_last_click = icon;
    desktop_last_click_time = now;
    if (icon >= 0) {
        char path[FS_PATH_MAX];
        path_join(known_path(CIEL_PATH_DESKTOP), desktop_icons[icon].name, path, sizeof(path));
        if (*path)
            wm_drag_icon(ev->x, ev->y, path);
    }
}

bool shell_desktop_icon_key(const key_event_t *ev)
{
    if (wm_focused())
        return false;
    const char *name = desktop_selected >= 0 ? shell_desktop_label(desktop_selected) : NULL;
    if (ev->mods & KMOD_CTRL) {
        unsigned key = ev->ch | 32;
        if (key == 'a') {
            for (size_t i = 0; i < desktop_icon_count; i++) {
                desktop_icons[i].selected = true;
                wm_expose_rect(desktop_icon_rect(i));
            }
            if (desktop_icon_count && desktop_selected < 0)
                desktop_selected = 0;
            return true;
        }
        if (key == 'v' || key == 'n' || key == 't') {
            shell_file_action(key == 'v' ? CIEL_FM_PASTE : key == 't' ? CIEL_FM_NEW_FILE :
                              CIEL_FM_NEW_DIR, NULL);
            return true;
        }
        if (name && (key == 'c' || key == 'x')) {
            shell_file_action(key == 'c' ? CIEL_FM_COPY : CIEL_FM_CUT, name);
            return true;
        }
    }
    if (name && ev->code == KEY_F2) {
        shell_file_action(CIEL_FM_RENAME, name);
        return true;
    }
    if (ev->code == KEY_DELETE) {
        bool any = desktop_selected >= 0;
        for (size_t i = 0; i < desktop_icon_count && !any; i++)
            any = desktop_icons[i].selected;
        if (any) {
            trash_selected_icons();
            return true;
        }
    }
    if (ev->code == KEY_PAGEUP || ev->code == KEY_PAGEDOWN) {
        switch_page(ev->code == KEY_PAGEDOWN);
        return true;
    }
    if (desktop_selected >= 0 && ev->code == KEY_ENTER) {
        shell_open_selected();
        return true;
    }
    if (desktop_icon_count && (ev->code == KEY_DOWN || ev->code == KEY_UP || ev->code == KEY_HOME)) {
        int index = ev->code == KEY_HOME ? 0 : desktop_selected + (ev->code == KEY_DOWN ? 1 : -1);
        shell_desktop_select(CLAMP(index, 0, (int)desktop_icon_count - 1));
        return true;
    }
    return false;
}

const char *shell_desktop_label(size_t index)
{
    return index < desktop_icon_count ? desktop_icons[index].name : NULL;
}
