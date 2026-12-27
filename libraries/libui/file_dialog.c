#include <ciel/file_dialog.h>
#include <ciel/string.h>

enum { LIST, PATH_FIELD, NAME_FIELD, STEP = 22, TOP = 64 };

typedef struct {
    ciel_dialog_t dialog;
    ciel_box_t location, name, up, home, disks, prev, next;
    int rows, top;
} layout_t;

static bool inside(ciel_box_t b, int x, int y)
{
    return x >= b.x && x < b.x + b.width && y >= b.y && y < b.y + b.height;
}

static bool fits(const ciel_file_dialog_t *d, unsigned width, unsigned height)
{
    return width >= 268 && height >= (d->mode == CIEL_FILE_SAVE ? 228u : 198u);
}

static layout_t layout(const ciel_file_dialog_t *d, int width, int height)
{
    int bar = d->standalone ? 0 : CIEL_MENU_HEIGHT;
    height -= bar;
    int w = d->standalone ? width : width > 540 ? 520 : width - 12;
    int h = d->standalone ? height : height > 420 ? 400 : height - 12;
    int x = (width - w) / 2, y = bar + (height - h) / 2;
    int top = d->standalone ? TOP - 24 : TOP;
    int tools = y + top - 33;
    bool save = d->mode == CIEL_FILE_SAVE, folder = d->mode == CIEL_FILE_FOLDER;
    int rows = (h - top - 76 - (save ? 30 : 0)) / STEP;
    return (layout_t){
        .top = top,
        .dialog = {{x, y, w, h}, d->standalone ? NULL : save ? "Save as" : folder ? "Select folder" :
                   d->mode == CIEL_FILE_MULTI ? "Open files" : "Open file",
                   save ? "Save" : folder ? "Use folder" : "Open", "Cancel"},
        .up = {x + 10, tools, 32, 26}, .home = {x + 45, tools, 32, 26},
        .disks = {x + 80, tools, 32, 26}, .location = {x + 119, tools, w - 129, 26},
        .name = {x + 66, y + h - 101, w - 76, 25},
        .prev = {x + w - 79, y + h - 70, 33, 23},
        .next = {x + w - 43, y + h - 70, 33, 23}, .rows = rows > 0 ? rows : 1
    };
}

static bool matches(const char *name, const char *filter)
{
    if (!filter || !*filter)
        return true;
    const char *ext = NULL;
    for (; *name; name++)
        if (*name == '.')
            ext = name + 1;
    if (!ext || !*ext)
        return false;
    while (*filter) {
        const char *part = filter;
        while (*filter && *filter != ',')
            filter++;
        unsigned n = filter - part, i = 0;
        while (i < n && ext[i] && (part[i] | 32) == (ext[i] | 32))
            i++;
        if (i == n && !ext[i])
            return true;
        if (*filter)
            filter++;
    }
    return false;
}

static bool load(ciel_file_dialog_t *d, const char *path, unsigned page)
{
    char full[CIEL_PATH_MAX];
    if (ciel_path_join(d->directory, path, full, sizeof(full))) {
        d->error = "Invalid path";
        return false;
    }
    int fd = ciel_opendir(full);
    if (fd < 0) {
        d->error = "Cannot open folder";
        return false;
    }
    ciel_dirent_t entries[CIEL_FILE_PAGE], entry;
    unsigned skip = page * CIEL_FILE_PAGE, count = 0;
    int result;
    while ((result = ciel_readdir(fd, &entry)) == 1) {
        if (entry.name[0] == '.')
            continue;
        ciel_dirent_t target;
        const char *name = entry.name;
        if (entry.type == CIEL_DIRENT_SYMLINK) {
            char link[CIEL_PATH_MAX];
            if (ciel_path_join(full, entry.name, link, sizeof(link)) || ciel_stat(link, &target) != 1)
                continue;
            entry.type = target.type;
            entry.size = target.size;
            name = target.name;
        }
        if (entry.type != CIEL_DIRENT_DIR &&
            (d->mode == CIEL_FILE_FOLDER || !matches(name, d->filter)))
            continue;
        if (skip) {
            skip--;
            continue;
        }
        if (count == CIEL_FILE_PAGE)
            break;
        entries[count++] = entry;
    }
    ciel_close(fd);
    if (result < 0 || (page && !count)) {
        d->error = "Folder changed. Refresh with F5";
        return false;
    }
    if (strcmp(d->directory, full))
        d->picked = 0;
    ciel_strlcpy(d->directory, full, sizeof(d->directory));
    ciel_strlcpy(d->location, full, sizeof(d->location));
    ciel_input_begin(&d->path_edit, full, false);
    memcpy(d->entries, entries, count * sizeof(entry));
    d->more = result == 1;
    d->count = count;
    d->page = page;
    d->row = d->first = d->focus = 0;
    d->path_edit.dragging = d->name_edit.dragging = false;
    d->clicked = UINT32_MAX;
    d->error = NULL;
    return true;
}

int ciel_file_begin(ciel_file_dialog_t *d, unsigned mode, const char *directory,
                    const char *filter, const char *name)
{
    if (!d || mode > CIEL_FILE_SAVE || !directory || *directory != '/')
        return -1;
    memset(d, 0, sizeof(*d));
    d->mode = mode;
    d->filter = filter;
    d->directory[0] = '/';
    if (name && ciel_strlcpy(d->name, name, sizeof(d->name)) >= sizeof(d->name))
        return -1;
    if (!load(d, directory, 0))
        return -1;
    ciel_input_begin(&d->name_edit, d->name, true);
    if (mode == CIEL_FILE_SAVE)
        d->focus = NAME_FIELD;
    return 0;
}

int ciel_file_beside(ciel_file_dialog_t *d, unsigned mode, const char *document,
                     unsigned fallback, const char *filter)
{
    char dir[CIEL_PATH_MAX];
    const char *name = NULL;
    if (document && *document == '/') {
        if (ciel_strlcpy(dir, document, sizeof(dir)) >= sizeof(dir))
            return -1;
        unsigned start = strlen(dir);
        while (start > 1 && dir[start - 1] != '/')
            start--;
        if (mode == CIEL_FILE_SAVE)
            name = document + start;
        dir[start > 1 ? start - 1 : 1] = 0;
        if (!ciel_file_begin(d, mode, dir, filter, name))
            return 0;
    }
    if (!ciel_path(fallback, NULL, dir, sizeof(dir)) &&
        !ciel_file_begin(d, mode, dir, filter, name))
        return 0;
    return ciel_file_begin(d, mode, "/", filter, name);
}

static unsigned pick_index(const ciel_file_dialog_t *d, const char *name)
{
    unsigned i = 0;
    while (i < d->picked && strcmp(d->picks[i], name))
        i++;
    return i;
}

static void toggle(ciel_file_dialog_t *d, const char *name)
{
    unsigned i = pick_index(d, name);
    if (i < d->picked) {
        d->picked--;
        if (i < d->picked)
            memmove(d->picks[i], d->picks[i + 1], (d->picked - i) * CIEL_NAME_MAX);
    } else if (i == CIEL_FILE_PICKS)
        d->error = "Selection full";
    else
        ciel_strlcpy(d->picks[d->picked++], name, CIEL_NAME_MAX);
}

int ciel_file_result(const ciel_file_dialog_t *d, unsigned index, char *path, unsigned capacity)
{
    if (index >= d->picked)
        return -1;
    return ciel_path_join(d->directory, d->folder_result ? "." : d->picks[index], path, capacity);
}

static void tool(ciel_canvas_t *c, ciel_box_t b, const char *icon)
{
    ciel_canvas_button(c, b.x, b.y, b.width, b.height, NULL, false);
    ciel_canvas_icon(c, icon, b.x + 8, b.y + 5, 16);
}

static ciel_scrollbar_t scrollbar(const ciel_file_dialog_t *d, layout_t l)
{
    ciel_box_t b = l.dialog.box;
    return (ciel_scrollbar_t){b.x + b.width - 26, b.y + l.top, 16, l.rows * STEP,
                              d->first, l.rows, d->count};
}

void ciel_file_paint(ciel_file_dialog_t *d, ciel_canvas_t *c)
{
    if (!fits(d, c->surface_width, c->surface_height)) {
        ciel_canvas_fill(c, 0, d->standalone ? 0 : CIEL_MENU_HEIGHT, c->surface_width, c->surface_height,
                         c->theme->panel);
        ciel_canvas_text(c, 8, CIEL_MENU_HEIGHT + 12, c->surface_width - 16,
                         "Enlarge to browse", c->theme->foreground);
        ciel_canvas_text(c, 8, CIEL_MENU_HEIGHT + 34, c->surface_width - 16,
                         "Esc to cancel", c->theme->muted);
        return;
    }
    layout_t l = layout(d, c->surface_width, c->surface_height);
    ciel_box_t b = l.dialog.box;
    const ciel_gui_theme_t *t = c->theme;
    ciel_canvas_dialog(c, l.dialog);
    tool(c, l.up, "up");
    tool(c, l.home, "home");
    tool(c, l.disks, "drive");
    ciel_canvas_input(c, l.location, d->location, &d->path_edit, d->focus == PATH_FIELD);
    int x = b.x + 10, y = b.y + l.top, w = b.width - 20;
    if (d->row < d->first)
        d->first = d->row;
    if (d->row >= d->first + l.rows)
        d->first = d->row + 1 - l.rows;
    ciel_canvas_fill(c, x, y, w, l.rows * STEP, t->surface);
    ciel_canvas_frame(c, x - 1, y - 1, w + 2, l.rows * STEP + 2, t->border);
    if (d->count > (unsigned)l.rows) {
        ciel_canvas_scrollbar(c, scrollbar(d, l));
        w -= 16;
    }
    if (!d->count)
        ciel_canvas_text(c, x + 8, y + 4, w - 16, "No matching items", t->muted);
    for (unsigned i = d->first; i < d->count && i < d->first + l.rows; i++, y += STEP) {
        const ciel_dirent_t *entry = d->entries + i;
        bool selected = d->row == i && d->focus == LIST;
        bool dir = entry->type == CIEL_DIRENT_DIR;
        if (selected)
            ciel_canvas_fill(c, x, y, w, STEP, t->selection);
        int left = x + 6;
        if (d->mode == CIEL_FILE_MULTI) {
            if (!dir)
                ciel_canvas_checkbox(c, left, y + 3, 18, "", pick_index(d, entry->name) < d->picked, false);
            left += 22;
        }
        ciel_canvas_icon(c, dir ? "folder" : "file", left, y + 3, 16);
        ciel_canvas_text(c, left + 23, y + 3, w - (left - x) - 27, entry->name,
                         selected ? t->accent_text : t->foreground);
    }
    if (d->mode == CIEL_FILE_SAVE) {
        ciel_canvas_text(c, x, l.name.y + 4, 52, "Name:", t->foreground);
        ciel_canvas_input(c, l.name, d->name, &d->name_edit, d->focus == NAME_FIELD);
    }
    char count[32];
    ciel_u32(count, d->picked);
    ciel_strlcpy(count + strlen(count), " selected", 16);
    const char *note = d->error ? d->error : d->picked ? count :
                       d->mode == CIEL_FILE_FOLDER ? "Select this folder or enter another" :
                       d->filter ? d->filter : "All files";
    ciel_canvas_text(c, x, l.prev.y + 4, w - 82, note, d->error ? t->danger : t->muted);
    if (d->page)
        ciel_canvas_button(c, l.prev.x, l.prev.y, 33, 23, "<", false);
    if (d->more)
        ciel_canvas_button(c, l.next.x, l.next.y, 33, 23, ">", false);
    if (d->mode == CIEL_FILE_MULTI && b.width >= 350)
        ciel_canvas_button(c, x, b.y + b.height - 38, 94, 27, "Use folder", false);
}

static void navigate_location(ciel_file_dialog_t *d)
{
    if (load(d, d->location, 0) && d->mode == CIEL_FILE_SAVE) {
        d->focus = NAME_FIELD;
        ciel_input_begin(&d->name_edit, d->name, true);
    }
}

static int accept(ciel_file_dialog_t *d, bool activate, bool folder)
{
    ciel_dirent_t *item = d->count ? d->entries + d->row : NULL;
    if (folder || (!activate && d->mode == CIEL_FILE_FOLDER)) {
        d->folder_result = true;
        d->picked = 1;
        return CIEL_DIALOG_ACCEPT;
    }
    if (item && item->type == CIEL_DIRENT_DIR &&
        (activate || (!d->picked && d->mode != CIEL_FILE_SAVE))) {
        load(d, item->name, 0);
        return CIEL_DIALOG_WAIT;
    }
    if (d->mode == CIEL_FILE_SAVE) {
        if (activate && item)
            ciel_strlcpy(d->name, item->name, sizeof(d->name));
        if (!*d->name || !strcmp(d->name, ".") || !strcmp(d->name, "..") ||
            !matches(d->name, d->filter)) {
            d->error = "Choose a valid name and extension";
            return CIEL_DIALOG_WAIT;
        }
        for (char *p = d->name; *p; p++)
            if (*p == '/') {
                d->error = "Name cannot contain /";
                return CIEL_DIALOG_WAIT;
            }
        ciel_strlcpy(d->picks[0], d->name, CIEL_NAME_MAX);
        d->picked = 1;
    } else if (!d->picked && item && item->type == CIEL_DIRENT_FILE)
        toggle(d, item->name);
    if (!d->picked)
        return CIEL_DIALOG_WAIT;
    for (unsigned i = 0; i < d->picked; i++) {
        char path[CIEL_PATH_MAX];
        ciel_dirent_t info;
        int result = ciel_file_result(d, i, path, sizeof(path)) ? CIEL_ERR_INVALID :
                     ciel_stat(path, &info);
        if (!(result == 1 && info.type == CIEL_DIRENT_FILE) &&
            !(d->mode == CIEL_FILE_SAVE && result == CIEL_ERR_NOT_FOUND)) {
            d->error = "Unavailable path. Select again";
            d->picked = 0;
            return CIEL_DIALOG_WAIT;
        }
    }
    return CIEL_DIALOG_ACCEPT;
}

int ciel_file_event(ciel_file_dialog_t *d, ciel_widget_view_t *v, const ciel_gui_event_t *e)
{
    layout_t l = layout(d, v->width, v->height);
    ciel_box_t b = l.dialog.box;
    bool key = e->type == CIEL_GUI_KEY;
    bool mouse = e->type == CIEL_GUI_MOUSE;
    bool click = mouse && (e->code & CIEL_GUI_MOUSE_LEFT);
    bool save = d->mode == CIEL_FILE_SAVE;
    if (!v->popup.count && mouse && (e->code & CIEL_GUI_MOUSE_RIGHT) &&
        fits(d, v->width, v->height)) {
        if (inside(l.location, e->x, e->y))
            d->focus = PATH_FIELD;
        else if (save && inside(l.name, e->x, e->y))
            d->focus = NAME_FIELD;
        else
            return CIEL_DIALOG_WAIT;
    }
    if ((d->focus == PATH_FIELD && ciel_input_popup(v, e, l.location, &d->path_edit,
                                                     d->location, sizeof(d->location))) ||
        (d->focus == NAME_FIELD && ciel_input_popup(v, e, l.name, &d->name_edit,
                                                     d->name, sizeof(d->name))))
        return CIEL_DIALOG_WAIT;
    if (e->type == CIEL_GUI_BLUR)
        d->path_edit.dragging = d->name_edit.dragging = false;
    if (!key && !click && !(mouse && (e->ch || d->path_edit.dragging || d->name_edit.dragging)))
        return CIEL_DIALOG_WAIT;
    v->dirty = true;
    d->error = NULL;
    if (key && e->code == CIEL_KEY_ESCAPE)
        return CIEL_DIALOG_CANCEL;
    if (!fits(d, v->width, v->height))
        return CIEL_DIALOG_WAIT;
    if (key && (e->mods & CIEL_MOD_CTRL) && (e->ch | 32) == 'l') {
        d->focus = PATH_FIELD;
        ciel_input_begin(&d->path_edit, d->location, true);
        return CIEL_DIALOG_WAIT;
    }
    if (key && e->code == CIEL_KEY_TAB) {
        unsigned fields = save ? 3 : 2;
        d->focus = (d->focus + (e->mods & CIEL_MOD_SHIFT ? fields - 1 : 1)) % fields;
        return CIEL_DIALOG_WAIT;
    }
    if (click) {
        d->focus = inside(l.location, e->x, e->y) ? PATH_FIELD :
                   save && inside(l.name, e->x, e->y) ? NAME_FIELD : LIST;
        int button = ciel_dialog_event(l.dialog, e);
        if (button == CIEL_DIALOG_CANCEL)
            return button;
        if (button == CIEL_DIALOG_ACCEPT && strcmp(d->location, d->directory)) {
            navigate_location(d);
            return CIEL_DIALOG_WAIT;
        }
        if (button == CIEL_DIALOG_ACCEPT)
            return accept(d, false, false);
        if (d->mode == CIEL_FILE_MULTI && b.width >= 350 &&
            inside((ciel_box_t){b.x + 10, b.y + b.height - 38, 94, 27}, e->x, e->y))
            return accept(d, false, true);
    }
    if (d->focus == PATH_FIELD && key && e->code == CIEL_KEY_ENTER) {
        navigate_location(d);
        return CIEL_DIALOG_WAIT;
    }
    if ((d->focus == PATH_FIELD && ciel_input_event(&d->path_edit, l.location, d->location,
                                                    sizeof(d->location), e)) ||
        (d->focus == NAME_FIELD && ciel_input_event(&d->name_edit, l.name, d->name,
                                                    sizeof(d->name), e)))
        return CIEL_DIALOG_WAIT;
    if (key && e->code == CIEL_KEY_ENTER && strcmp(d->location, d->directory)) {
        navigate_location(d);
        return CIEL_DIALOG_WAIT;
    }
    if (key && e->code == CIEL_KEY_ENTER)
        return accept(d, d->focus == LIST && d->count && !d->picked,
                      (e->mods & CIEL_MOD_CTRL) &&
                      (d->mode == CIEL_FILE_FOLDER || d->mode == CIEL_FILE_MULTI));
    if (key || (mouse && e->ch))
        d->clicked = UINT32_MAX;
    if ((click && inside(l.up, e->x, e->y)) || (key && e->code == CIEL_KEY_BACKSPACE))
        load(d, "..", 0);
    else if (click && (inside(l.home, e->x, e->y) || inside(l.disks, e->x, e->y))) {
        char path[CIEL_PATH_MAX];
        if (!ciel_path(inside(l.home, e->x, e->y) ? CIEL_PATH_HOME : CIEL_PATH_VOLUMES,
                       NULL, path, sizeof(path)))
            load(d, path, 0);
    } else if (key && e->code == CIEL_KEY_F5)
        load(d, ".", 0);
    else if (key && e->code == CIEL_KEY_HOME)
        d->row = 0;
    else if (key && e->code == CIEL_KEY_END && d->count)
        d->row = d->count - 1;
    else if (click && inside((ciel_box_t){b.x + 10, b.y + l.top, b.width - 20, STEP * l.rows},
                              e->x, e->y)) {
        if (d->count > (unsigned)l.rows && e->x >= b.x + b.width - 26) {
            int first = ciel_scrollbar_position(scrollbar(d, l), e->y);
            d->first = first;
            if (d->row < d->first)
                d->row = d->first;
            else if (d->row >= d->first + l.rows)
                d->row = d->first + l.rows - 1;
            d->clicked = UINT32_MAX;
            return CIEL_DIALOG_WAIT;
        }
        unsigned i = d->first + (e->y - b.y - l.top) / STEP;
        if (i < d->count) {
            d->row = i;
            ciel_dirent_t *item = d->entries + i;
            bool file = item->type == CIEL_DIRENT_FILE;
            if (save && file) {
                ciel_strlcpy(d->name, item->name, sizeof(d->name));
                ciel_input_begin(&d->name_edit, d->name, false);
            }
            if (file && d->mode == CIEL_FILE_MULTI &&
                (e->x < b.x + 38 || (CIEL_MOUSE_KEYS(e->mods) & CIEL_MOD_CTRL))) {
                toggle(d, item->name);
                d->clicked = UINT32_MAX;
            } else {
                ciel_load_info_t clock = {0};
                if (!ciel_loadinfo(&clock) && i == d->clicked && clock.uptime_ms - d->click_time < 450)
                    return accept(d, true, false);
                d->clicked = i;
                d->click_time = clock.uptime_ms;
            }
        }
    } else if (key && e->ch == ' ' && d->mode == CIEL_FILE_MULTI && d->count &&
               d->entries[d->row].type == CIEL_DIRENT_FILE)
        toggle(d, d->entries[d->row].name);
    else {
        bool up = (key && e->code == CIEL_KEY_UP) || (mouse && (int32_t)e->ch > 0);
        bool down = (key && e->code == CIEL_KEY_DOWN) || (mouse && (int32_t)e->ch < 0);
        if (up || down)
            d->focus = LIST;
        if (up && d->row)
            d->row--;
        else if (down && d->row + 1 < d->count)
            d->row++;
        else if (d->more && (down || (key && e->code == CIEL_KEY_PAGEDOWN) ||
                              (click && inside(l.next, e->x, e->y))))
            load(d, ".", d->page + 1);
        else if (d->page && (up || (key && e->code == CIEL_KEY_PAGEUP) ||
                              (click && inside(l.prev, e->x, e->y)))) {
            if (load(d, ".", d->page - 1) && d->count)
                d->row = d->count - 1;
        }
    }
    return CIEL_DIALOG_WAIT;
}
