#include <ciel/chooser.h>
#include <ciel/string.h>
#include <ciel/widgets.h>

#include "explorer.h"

enum {
    ACTION_OPEN = 1, ACTION_UP, ACTION_EDIT, ACTION_DELETE, ACTION_REFRESH,
    ACTION_BACK, ACTION_FORWARD, ACTION_HOME, ACTION_NEW_DIR,
    ACTION_NEW_FILE, ACTION_RENAME, ACTION_COPY, ACTION_CUT, ACTION_PASTE,
    ACTION_LOCATION, ACTION_FILTER, ACTION_DETAILS, ACTION_LIST, ACTION_TREE, ACTION_PLACES,
    ACTION_HIDDEN, ACTION_OPEN_WITH, ACTION_VOLUMES, ACTION_DEFAULTS, ACTION_HELP,
    ACTION_CLOSE, ACTION_ROOT,
};
enum { MODE_BROWSE, MODE_NEW_DIR, MODE_NEW_FILE, MODE_RENAME,
       MODE_DELETE, MODE_LOCATION, MODE_CONTEXT, MODE_CHOOSER, MODE_FILTER,
       MODE_HISTORY, MODE_HELP };

#define ITEM(text, id) {.label = text, .action = ACTION_##id}
static ciel_menu_item_t file_items[] = {
    ITEM("Open", OPEN), ITEM("Open with...", OPEN_WITH), ITEM("New folder", NEW_DIR),
    ITEM("New file", NEW_FILE), ITEM("Rename", RENAME), ITEM("Delete", DELETE),
    ITEM("Close", CLOSE)
};
static ciel_menu_item_t edit_items[] = {
    ITEM("Cut", CUT), ITEM("Copy", COPY), ITEM("Paste", PASTE), ITEM("Edit as text", EDIT)
};
static ciel_menu_item_t view_items[] = {
    ITEM("Details", DETAILS), ITEM("List", LIST), ITEM("Places", PLACES),
    ITEM("Tree", TREE), ITEM("Show hidden", HIDDEN), ITEM("Refresh", REFRESH)
};
static ciel_menu_item_t go_items[] = {
    ITEM("Back", BACK), ITEM("Forward", FORWARD), ITEM("Up", UP),
    ITEM("Home", HOME), ITEM("Ciel (/)", ROOT), ITEM("Volumes", VOLUMES),
    ITEM("Location...", LOCATION)
};
static ciel_menu_item_t tools_items[] = {
    ITEM("Filter folder...", FILTER), ITEM("Default apps...", DEFAULTS)
};
static const ciel_menu_item_t help_items[] = {ITEM("Keyboard help", HELP)};
static const ciel_menu_t menus[] = {
    CIEL_MENU("File", file_items), CIEL_MENU("Edit", edit_items),
    CIEL_MENU("View", view_items), CIEL_MENU("Go", go_items),
    CIEL_MENU("Tools", tools_items), CIEL_MENU("Help", help_items)
};
#undef ITEM

static ciel_widget_view_t ui;
static browser_t browser;
static char filter[CIEL_NAME_MAX], picture[PATH_CAP];
static bool closing;
static unsigned history_pick;
static char cwd[PATH_CAP], home[PATH_CAP], volumes[PATH_CAP];
static bool show_hidden;
static entry_t first_page[MAX_ENTRIES], pending;
_Static_assert(sizeof(first_page) + CIEL_GUI_IMAGE_WIDTH * CIEL_GUI_IMAGE_HEIGHT * 4
               <= CIEL_ARENA_MAX, "directory cache and thumbnail must fit together");
static entry_t *entries = first_page, *cached;
static int directory = -1, watch = -1, generation, cached_page = -1;
static unsigned cached_count;
static bool cached_more;
static char preview_lines[MAX_PREVIEW_LINES][64];
static unsigned count, selected, scroll, preview_count;
static unsigned page;
static bool more;
static int preview;
static char preview_path[PATH_CAP];
static ciel_dirent_t home_dirs[8];
static unsigned home_count;
static char mounts[8][CIEL_NAME_MAX];
static unsigned mount_count;
static char history[10][PATH_CAP];
static unsigned history_count, history_at;
static int mode, dragging, drag_moved;
static unsigned drag_source;
static unsigned last_click = MAX_ENTRIES, last_click_ms;
static char form[PATH_CAP], notice[96];
static ciel_chooser_t chooser;
static int menu_x, menu_y;
static void refresh(void);
static void set_notice(const char *text);

bool has_suffix(const char *name, const char *suffix)
{
    size_t n = strlen(name), m = strlen(suffix);
    if (n < m)
        return false;
    for (size_t i = 0; i < m; i++) {
        char c = name[n - m + i];
        if (c >= 'A' && c <= 'Z')
            c = (char)(c - 'A' + 'a');
        if (c != suffix[i])
            return false;
    }
    return true;
}

static void join_path(const char *name, char path[PATH_CAP])
{
    if (ciel_path_join(cwd, name, path, PATH_CAP) < 0)
        path[0] = 0;
}

static bool bundle_info(const entry_t *entry, ciel_app_info_t *app)
{
    if (entry->file.type != CIEL_DIRENT_DIR || !has_suffix(entry->file.name, ".app"))
        return false;
    char path[PATH_CAP];
    join_path(entry->file.name, path);
    return ciel_app_info(path, app) == 0;
}

static void parent(char path[PATH_CAP])
{
    unsigned length = strlen(path);
    while (length > 1 && path[length - 1] != '/')
        length--;
    path[length > 1 ? length - 1 : 1] = '\0';
}

static void navigate(const char *path, bool remember)
{
    ciel_dirent_t node;
    if (ciel_stat(path, &node) != 1 || node.type != CIEL_DIRENT_DIR) {
        ciel_strlcpy(notice, "Directory not found", sizeof(notice));
        ui.dirty = true;
        return;
    }
    if (remember && strcmp(cwd, path) != 0) {
        if (history_at + 1 < history_count)
            history_count = history_at + 1;
        if (history_count == 10) {
            memmove(history[0], history[1], 9 * PATH_CAP);
            history_count--;
            history_at--;
        }
        ciel_strlcpy(history[history_count++], path, PATH_CAP);
        history_at = history_count - 1;
    }
    ciel_strlcpy(cwd, path, sizeof(cwd));
    filter[0] = 0;
    browser.place_scroll = 0;
    page = 0;
    selected = scroll = preview = 0;
    notice[0] = '\0';
    refresh();
}

static void close_directory(void)
{
    if (directory >= 0)
        ciel_close(directory);
    directory = -1;
}

static unsigned visible_rows(void)
{
    int usable = (int)ui.height - LIST_Y - STATUS_H;
    return usable >= ROW_H ? (unsigned)usable / ROW_H : 1;
}

static char lower(char ch)
{
    return ch >= 'A' && ch <= 'Z' ? ch + 'a' - 'A' : ch;
}

static bool matches(const char *name)
{
    if (!show_hidden && *name == '.')
        return false;
    if (!*filter)
        return true;
    for (; *name; name++) {
        unsigned i = 0;
        while (filter[i] && lower(filter[i]) == lower(name[i]))
            i++;
        if (!filter[i])
            return true;
    }
    return false;
}

static int compare(const entry_t *a, const entry_t *b)
{
    if (browser.sort < 0 && a->file.type != b->file.type)
        return a->file.type == CIEL_DIRENT_DIR ? -1 : 1;
    if (browser.sort == COL_SIZE && a->file.size != b->file.size)
        return a->file.size > b->file.size ? 1 : -1;
    if (browser.sort == COL_DATE && a->date != b->date)
        return a->date > b->date ? 1 : -1;
    if (browser.sort == COL_TYPE) {
        int result = strcmp(a->type, b->type);
        if (result)
            return result;
    }
    return strcmp(display_name(a), display_name(b));
}

static void sort_page(void)
{
    for (unsigned i = 1; i < count; i++) {
        entry_t entry = entries[i];
        unsigned j = i;
        while (j) {
            int order = compare(&entries[j - 1], &entry);
            if (browser.descending ? order >= 0 : order <= 0)
                break;
            entries[j] = entries[j - 1];
            j--;
        }
        entries[j] = entry;
    }
}

static void read_page(unsigned skip, bool resume)
{
    last_click = MAX_ENTRIES;
    count = 0;
    more = false;
    if (resume)
        entries[count++] = pending;
    int result = directory;
    while (directory >= 0) {
        entry_t entry = {0};
        result = ciel_readdir_dated(directory, &entry.file, &entry.date);
        if (result != 1)
            break;
        if (!matches(entry.file.name))
            continue;
        if (skip) {
            skip--;
            continue;
        }
        describe_entry(&entry);
        /* Resolve manifests once per listing, never per 64x64 paint tile. */
        ciel_app_info_t app;
        if (bundle_info(&entry, &app)) {
            ciel_strlcpy(entry.app_name, app.name, sizeof(entry.app_name));
            ciel_strlcpy(entry.app_icon, app.icon, sizeof(entry.app_icon));
            entry.type = "Application";
        }
        if (count == MAX_ENTRIES) {
            pending = entry;
            more = true;
            break;
        }
        entries[count++] = entry;
    }
    if (!more)
        close_directory();
    if (result < 0)
        set_notice(ciel_strerror(result));
    if (selected >= count)
        selected = count ? count - 1 : 0;
    sort_page();
    ui.dirty = true;
}

static void refresh(void)
{
    picture[0] = 0;
    close_directory();
    cached_page = -1;
    /* Register before listing: changes during a paged read must wake us. */
    if (watch >= 0)
        ciel_close(watch);
    watch = ciel_watch(cwd);
    if (watch < 0)
        generation = ciel_fs_action(CIEL_FS_GENERATION, NULL, NULL);
    directory = ciel_opendir(cwd);
    read_page(page * MAX_ENTRIES, false);
    if (!count && page) {
        page = scroll = selected = 0;
        directory = ciel_opendir(cwd);
        read_page(0, false);
    }
    home_count = 0;
    int fd = ciel_opendir(home);
    while (fd >= 0 && home_count < 8) {
        ciel_dirent_t entry;
        if (ciel_readdir(fd, &entry) != 1)
            break;
        if (entry.type == CIEL_DIRENT_DIR && entry.name[0] != '.')
            home_dirs[home_count++] = entry;
    }
    if (fd >= 0)
        ciel_close(fd);
    mount_count = 0;
    ciel_dirent_t volume;
    fd = ciel_opendir(volumes);
    while (fd >= 0 && mount_count < 8 && ciel_readdir(fd, &volume) == 1) {
        ciel_strlcpy(mounts[mount_count], volume.name, sizeof(mounts[0]));
        mount_count++;
    }
    if (fd >= 0)
        ciel_close(fd);
    ui.dirty = true;
}

static void turn_page(bool forward)
{
    picture[0] = 0;
    if (browser.pixels)
        thumbnail(&browser, NULL, cached ? sizeof(first_page) : 0);
    unsigned target = forward ? page + 1 : page - 1;
    selected = forward ? 0 : MAX_ENTRIES - 1;
    scroll = 0;
    last_click = MAX_ENTRIES;
    if (watch < 0 && generation != ciel_fs_action(CIEL_FS_GENERATION, NULL, NULL)) {
        page = 0;
        selected = 0;
        refresh();
        set_notice("Directory changed. Listing restarted.");
        return;
    }
    if ((int)target == cached_page) {
        unsigned old_count = count;
        bool old_more = more;
        count = cached_count;
        more = cached_more;
        cached_count = old_count;
        cached_more = old_more;
        cached_page = page;
        entry_t *old = entries;
        entries = cached;
        cached = old;
        sort_page();
        ui.dirty = true;
    } else if (forward && directory >= 0) {
        if (!cached)
            cached = ciel_resize_arena(sizeof(first_page));
        if (cached) {
            entry_t *old = entries;
            entries = cached;
            cached = old;
            cached_page = page;
            cached_count = count;
            cached_more = more;
        }
        read_page(0, true);
    } else {
        page = target;
        refresh();
        return;
    }
    page = target;
}

static void render_preview(void)
{
    for (unsigned i = 0; i < MAX_PREVIEW_LINES; i++)
        memset(preview_lines[i], 0, sizeof(preview_lines[i]));
    unsigned lines = 1;
    int fd = ciel_open(preview_path);
    if (fd < 0) {
        ciel_strlcpy(preview_lines[0], "Unable to read file.",
                      sizeof(preview_lines[0]));
    } else {
        char buffer[512];
        int length = ciel_read(fd, buffer, sizeof(buffer));
        ciel_close(fd);
        if (length > 0) {
            unsigned x = 0, y = 0;
            for (int i = 0; i < length; i++) {
                if (buffer[i] == '\n' || x + 1 >= sizeof(preview_lines[0])) {
                    x = 0;
                    if (++y == MAX_PREVIEW_LINES)
                        break;
                    lines = y + 1;
                }
                if (buffer[i] == '\n')
                    continue;
                if (y >= MAX_PREVIEW_LINES)
                    break;
                if (buffer[i] >= 32 && buffer[i] < 127)
                    preview_lines[y][x++] = buffer[i];
            }
        }
    }
    preview_count = lines;
    scroll = 0;
    ui.dirty = true;
}

static void choose_document(const char *path)
{
    int error = ciel_chooser_begin(&chooser, CIEL_DOCUMENT, path);
    if (error)
        set_notice(ciel_launch_message(error));
    else {
        mode = MODE_CHOOSER;
        ui.dirty = true;
    }
}

static void open_document(const char *path)
{
    int result = ciel_open_file(path);
    if (result == CIEL_APP_AMBIGUOUS)
        choose_document(path);
    else if (result == CIEL_APP_UNSUPPORTED) {
        ciel_strlcpy(preview_path, path, sizeof(preview_path));
        preview = 1;
        scroll = 0;
        render_preview();
    } else if (result < 0)
        set_notice(ciel_launch_message(result));
    else
        set_notice("");
}

static void enter_selected(void)
{
    if (selected >= count)
        return;
    char path[PATH_CAP];
    join_path(entries[selected].file.name, path);
    if (entries[selected].file.type == CIEL_DIRENT_DIR) {
        ciel_app_info_t app;
        if (bundle_info(&entries[selected], &app) && app.graphical) {
            int result = ciel_app_launch(app.id, NULL);
            if (result < 0)
                set_notice(ciel_launch_message(result));
            return;
        }
        navigate(path, true);
    } else
        open_document(path);
}

static void directory_changed(unsigned events)
{
    dragging = 0;
    if (events & CIEL_HANGUP) {
        char path[PATH_CAP];
        ciel_dirent_t dir;
        ciel_strlcpy(path, cwd, sizeof(path));
        do {
            parent(path);
        } while (strcmp(path, "/") &&
                 (ciel_stat(path, &dir) != 1 || dir.type != CIEL_DIRENT_DIR));
        mode = MODE_BROWSE;
        navigate(path, true);
        set_notice("Folder moved or removed.");
        return;
    }

    char name[CIEL_NAME_MAX] = "";
    if (selected < count)
        ciel_strlcpy(name, entries[selected].file.name, sizeof(name));
    refresh();
    for (unsigned i = 0; i < count; i++)
        if (!strcmp(entries[i].file.name, name)) {
            selected = i;
            break;
        }
    /* A pending confirmation must never apply to a different row. */
    if (mode == MODE_DELETE || mode == MODE_RENAME || mode == MODE_CONTEXT ||
        mode == MODE_CHOOSER) {
        mode = MODE_BROWSE;
        set_notice("Folder changed. Select the item again.");
    }
    if (preview)
        render_preview();
    else if (selected < scroll)
        scroll = selected;
    else if (selected >= scroll + visible_rows())
        scroll = selected - visible_rows() + 1;
}

/* Store tree links as offsets into cwd instead of copying every ancestor. */
static struct {
    const char *base, *name;
    unsigned prefix;
} destinations[MAX_PLACES];
static char components[PATH_CAP];

static void place(const char *label, const char *icon, const char *base,
                  const char *name, unsigned prefix, unsigned depth, bool divider)
{
    if (browser.place_count == MAX_PLACES)
        return;
    int i = browser.place_count++;
    destinations[i].base = base;
    destinations[i].name = name;
    destinations[i].prefix = prefix;
    char path[PATH_CAP];
    bool current = prefix ? prefix == strlen(cwd) :
                   !ciel_path_join(base, name, path, sizeof(path)) && !strcmp(path, cwd);
    browser.places[i] = (place_t){label, icon, depth, current, divider};
}

static void build_sidebar(void)
{
    browser.place_count = 0;
    if (!browser.tree) {
        place("Home", "home", home, "", 0, 0, false);
        for (unsigned i = 0; i < home_count; i++)
            place(home_dirs[i].name, "folder", home, home_dirs[i].name, 0, 0, false);
        place("Ciel (/)", "drive", "/", "", 0, 0, true);
        place("Volumes", "folder_open", volumes, "", 0, 0, false);
        for (unsigned i = 0; i < mount_count; i++)
            place(mounts[i], "drive", volumes, mounts[i], 0, 0, false);
        return;
    }
    place("Ciel (/)", "drive", "/", "", 0, 0, false);
    ciel_strlcpy(components, cwd, sizeof(components));
    unsigned depth = 0, length = strlen(cwd);
    for (unsigned off = 1; off < length;) {
        unsigned start = off;
        while (off < length && components[off] != '/')
            off++;
        components[off] = 0;
        if (depth < 4)
            depth++;
        place(components + start, "folder_open", NULL, NULL, off, depth, false);
        off++;
    }
    for (unsigned i = 0; i < count && browser.place_count < MAX_PLACES; i++)
        if (entries[i].file.type == CIEL_DIRENT_DIR)
            place(entries[i].file.name, "folder", cwd, entries[i].file.name, 0, depth + 1, false);
}

static void open_place(int i)
{
    char path[PATH_CAP];
    unsigned length = destinations[i].prefix;
    if (length)
        ciel_strlcpy(path, cwd, length + 1);
    else if (ciel_path_join(destinations[i].base, destinations[i].name, path, sizeof(path)))
        return;
    navigate(path, true);
}

static void update_menus(void)
{
    bool nothing = preview || selected >= count;
    bool no_file = nothing || entries[selected].file.type != CIEL_DIRENT_FILE;
    file_items[0].disabled = file_items[4].disabled = file_items[5].disabled = nothing;
    file_items[1].disabled = edit_items[3].disabled = no_file;
    file_items[2].disabled = file_items[3].disabled = edit_items[2].disabled = preview;
    edit_items[0].disabled = edit_items[1].disabled = nothing;
    view_items[0].checked = !browser.simple;
    view_items[1].checked = browser.simple;
    view_items[2].checked = !browser.tree;
    view_items[3].checked = browser.tree;
    view_items[4].checked = show_hidden;
    view_items[4].disabled = tools_items[0].disabled = preview;
    go_items[0].disabled = !history_at;
    go_items[1].disabled = history_at + 1 >= history_count;
}

static int flush(void)
{
    if (ui.dirty) {
        browser.path = mode == MODE_LOCATION ? form : preview ? preview_path : cwd;
        browser.editing = mode == MODE_LOCATION;
        browser.filter = filter;
        browser.entries = entries;
        browser.count = preview ? preview_count : count;
        browser.lines = preview ? preview_lines : NULL;
        browser.selected = selected;
        browser.page = page;
        browser.more = more;
        unsigned rows = visible_rows();
        if (!preview && selected < scroll)
            scroll = selected;
        if (!preview && selected >= scroll + rows)
            scroll = selected - rows + 1;
        if (scroll + rows > browser.count)
            scroll = browser.count > rows ? browser.count - rows : 0;
        browser.scroll = scroll;
        update_menus();
        build_sidebar();
        if (browser.place_scroll >= browser.place_count)
            browser.place_scroll = 0;
        char path[PATH_CAP] = "";
        if (!browser.tree && !preview && selected < count && sidebar_width(ui.width) &&
            !strcmp(entries[selected].icon, "image_file"))
            join_path(entries[selected].file.name, path);
        if (strcmp(path, picture) || (!path[0] && browser.pixels)) {
            ciel_strlcpy(picture, path, sizeof(picture));
            thumbnail(&browser, path[0] ? path : NULL,
                      path[0] || cached ? sizeof(first_page) : 0);
        }
    }
    return ciel_widget_flush(&ui);
}

static int history_rows(void)
{
    int rows = ((int)ui.height - BAR - TOOLBAR - STATUS_H) / ROW_H;
    return (int)history_count < rows ? (int)history_count : rows;
}

static void paint(ciel_widget_view_t *view, ciel_canvas_t *canvas, void *context)
{
    (void)context;
    const ciel_gui_theme_t *theme = &view->theme;
    int w = view->width, h = view->height;
    paint_browser(canvas, &browser);
    if ((mode != MODE_BROWSE && mode != MODE_LOCATION) || preview || notice[0])
        ciel_canvas_gradient(canvas, 0, h - STATUS_H + 2, w, STATUS_H - 2, 0xe8eef8, 0xd2deee);
    if (mode == MODE_CHOOSER) {
        ciel_chooser_paint(&chooser, view, canvas);
    } else if (mode == MODE_CONTEXT) {
        int rows = has_suffix(form, ".elf") ? 3 : 2;
        ciel_canvas_fill(canvas, menu_x, menu_y, 156, rows * 26 + 4, theme->panel_light);
        ciel_canvas_frame(canvas, menu_x, menu_y, 156, rows * 26 + 4, theme->border);
        for (int i = 0; i < rows; i++) {
            int y = menu_y + i * 26 + 6;
            ciel_canvas_icon(canvas, i == 2 ? "app" : i ? "settings" : "folder",
                             menu_x + 8, y, 16);
            ciel_canvas_text(canvas, menu_x + 32, y, 118,
                             i == 2 ? "Run program" : i ? "Open with..." : "Open",
                             theme->foreground);
        }
    } else if (mode == MODE_HISTORY) {
        int width = address_end(w) - ADDRESS_X;
        int top = BAR + TOOLBAR - 7, n = history_rows();
        ciel_canvas_fill(canvas, ADDRESS_X, top, width, n * ROW_H + 2, 0xffffff);
        ciel_canvas_frame(canvas, ADDRESS_X, top, width, n * ROW_H + 2, theme->border);
        for (int i = 0; i < n; i++) {
            unsigned index = history_count - 1 - i;
            int y = top + 1 + i * ROW_H;
            if (index == history_pick)
                ciel_canvas_fill(canvas, ADDRESS_X + 1, y, width - 2, ROW_H, theme->selection);
            ciel_canvas_text(canvas, ADDRESS_X + 6, y + 3, width - 12, history[index],
                             index == history_pick ? 0xffffff : theme->foreground);
        }
    } else if (mode == MODE_HELP) {
        static const char *const lines[] = {
            "Ctrl+L   Go to location", "Ctrl+F   Filter folder (Esc clears)",
            "Ctrl+H   Show hidden files", "Ctrl+O   Open with...",
            "Ctrl+N   New folder    Ctrl+T   New file",
            "Ctrl+Enter   Browse an app bundle", "F2   Rename     F5   Refresh"
        };
        int x = (w - 360) / 2, y = (h - 208) / 2;
        ciel_canvas_fill(canvas, x, y, 360, 208, theme->background);
        ciel_canvas_frame(canvas, x, y, 360, 208, theme->border);
        for (int i = 0; i < 7; i++)
            ciel_canvas_text(canvas, x + 14, y + 12 + 22 * i, 335, lines[i], theme->foreground);
        ciel_canvas_button(canvas, x + 140, y + 170, 80, 26, "Close", true);
    } else if (mode == MODE_DELETE) {
        ciel_canvas_text(canvas, 8, h - STATUS_H + 4, w - 16,
                          "Delete selected item? Enter yes / Esc cancel",
                          theme->danger);
    } else if (mode != MODE_BROWSE && mode != MODE_LOCATION) {
        const char *label = mode == MODE_NEW_DIR ? "New folder: " :
                            mode == MODE_NEW_FILE ? "New file: " :
                            mode == MODE_RENAME ? "Rename: " :
                            "Filter: ";
        ciel_canvas_text(canvas, 8, h - STATUS_H + 4, 100, label,
                          theme->foreground);
        int x = 8 + (int)strlen(label) * 8;
        int chars = (w - x - 26) / 8, skip = (int)strlen(form) - chars;
        const char *text = form + (skip > 0 ? skip : 0);
        ciel_canvas_text(canvas, x, h - STATUS_H + 4, w - x - 16, text, theme->foreground);
        ciel_canvas_fill(canvas, x + strlen(text) * 8, h - STATUS_H + 4, 1, 16, theme->foreground);
    } else if (notice[0] || preview) {
        ciel_canvas_text(canvas, 8, h - STATUS_H + 4, w - 16,
                          notice[0] ? notice : "Esc or Up: return to directory",
                          notice[0] ? theme->accent : theme->muted);
    }
}

static void begin_prompt(int next_mode, const char *initial)
{
    mode = next_mode;
    ciel_strlcpy(form, initial ? initial : "", sizeof(form));
    ui.dirty = true;
}

static void set_notice(const char *text)
{
    ciel_strlcpy(notice, text, sizeof(notice));
    ui.dirty = true;
}

static void finish_prompt(void)
{
    char path[PATH_CAP];
    int action = mode;
    mode = MODE_BROWSE;
    ui.dirty = true;
    if (action == MODE_FILTER) {
        if (strlen(form) >= sizeof(filter)) {
            set_notice("Filter is too long");
            return;
        }
        ciel_strlcpy(filter, form, sizeof(filter));
        page = selected = scroll = 0;
        notice[0] = 0;
        refresh();
        return;
    }
    if (action == MODE_LOCATION) {
        join_path(form, path);
        navigate(path, true);
        return;
    }
    if (action == MODE_DELETE) {
        if (selected < count) {
            join_path(entries[selected].file.name, path);
            int r = ciel_unlink(path);
            if (r < 0)
                set_notice(ciel_strerror(r));
            else {
                refresh();
                set_notice("Deleted");
            }
        }
        return;
    }
    if (!form[0] || strlen(form) >= sizeof(entries[0].file.name) ||
        strcmp(form, ".") == 0 || strcmp(form, "..") == 0) {
        set_notice("Invalid name");
        return;
    }
    for (const char *at = form; *at; at++)
        if (*at == '/') {
            set_notice("A name cannot contain /");
            return;
        }
    if (strlen(cwd) + strlen(form) + 2 > PATH_CAP) {
        set_notice("Path is too long");
        return;
    }
    join_path(form, path);
    int result = -1;
    if (action == MODE_NEW_DIR)
        result = ciel_mkdir(path);
    else if (action == MODE_NEW_FILE)
        result = ciel_replace_file(path, -1, NULL, 0);
    else if (action == MODE_RENAME && selected < count) {
        char source[PATH_CAP];
        join_path(entries[selected].file.name, source);
        result = strcmp(path, source) == 0 ? 0 :
                 ciel_rename(source, path);
    }
    if (result == 0) {
        refresh();
        set_notice("Done");
    } else {
        set_notice(ciel_strerror(result));
    }
}

static void copy_selection(bool move)
{
    if (selected >= count)
        return;
    char path[PATH_CAP];
    join_path(entries[selected].file.name, path);
    if (ciel_clipboard_set(path, strlen(path) + 1,
            move ? CIEL_CLIPBOARD_FILE_MOVE :
                   CIEL_CLIPBOARD_FILE_COPY) == 0)
        set_notice(move ? "Cut: choose destination and paste" :
                          "Copied: choose destination and paste");
    else
        set_notice("Clipboard unavailable");
}

static void paste(void)
{
    char source[PATH_CAP];
    unsigned kind;
    int size = ciel_clipboard_get(source, sizeof(source), &kind);
    if (size < 2 || size > PATH_CAP || source[size - 1] != '\0' ||
        strlen(source) != (unsigned)size - 1 || source[0] != '/' ||
        (kind != CIEL_CLIPBOARD_FILE_COPY &&
         kind != CIEL_CLIPBOARD_FILE_MOVE)) {
        set_notice("No file in clipboard");
        return;
    }
    const char *name = source;
    for (const char *at = source; *at; at++)
        if (*at == '/')
            name = at + 1;
    char target[PATH_CAP];
    if (strlen(cwd) + strlen(name) + 2 > PATH_CAP) {
        set_notice("Path is too long");
        return;
    }
    join_path(name, target);
    if (strcmp(source, target) == 0) {
        if (kind == CIEL_CLIPBOARD_FILE_MOVE) {
            set_notice("Already in this directory");
            return;
        }
        size_t len = strlen(target);
        if (len + 5 >= sizeof(target)) {
            set_notice("Path is too long");
            return;
        }
        ciel_strlcpy(target + len, "-copy", sizeof(target) - len);
    }
    int result = kind == CIEL_CLIPBOARD_FILE_COPY ?
                 ciel_copy(source, target) : ciel_rename(source, target);
    if (result < 0)
        set_notice(ciel_strerror(result));
    else {
        refresh();
        set_notice(kind == CIEL_CLIPBOARD_FILE_MOVE ? "Moved" : "Copied");
    }
}

static void on_action(ciel_widget_view_t *view, unsigned id, void *context)
{
    (void)context;
    view->dirty = true;
    last_click = MAX_ENTRIES;
    notice[0] = 0;
    switch (id) {
    case ACTION_CLOSE: closing = true; return;
    case ACTION_ROOT: navigate("/", true); return;
    case ACTION_VOLUMES: navigate(volumes, true); return;
    case ACTION_LOCATION: begin_prompt(MODE_LOCATION, cwd); return;
    case ACTION_HELP: mode = MODE_HELP; return;
    case ACTION_DETAILS:
    case ACTION_LIST: browser.simple = id == ACTION_LIST; return;
    case ACTION_TREE:
    case ACTION_PLACES:
        browser.tree = id == ACTION_TREE;
        browser.place_scroll = 0;
        return;
    case ACTION_HIDDEN:
        show_hidden = !show_hidden;
        page = selected = scroll = 0;
        refresh();
        return;
    case ACTION_DEFAULTS: {
        int result = ciel_app_launch("org.ciel.control_panel", "defaults");
        if (result < 0)
            set_notice(ciel_launch_message(result));
        return;
    }
    }
    if (id == ACTION_BACK || id == ACTION_FORWARD) {
        if (id == ACTION_BACK && history_at)
            history_at--;
        else if (id == ACTION_FORWARD && history_at + 1 < history_count)
            history_at++;
        else
            return;
        navigate(history[history_at], false);
    } else if (id == ACTION_HOME) {
        navigate(home, true);
    } else if (id == ACTION_UP) {
        if (preview) {
            preview = 0;
            scroll = 0;
        } else {
            char path[PATH_CAP];
            ciel_strlcpy(path, cwd, sizeof(path));
            parent(path);
            navigate(path, true);
        }
    } else if (id == ACTION_REFRESH) {
        if (preview)
            render_preview();
        else
            refresh();
    } else if (preview) {
        return;
    } else if (id == ACTION_PASTE) {
        paste();
    } else if (id == ACTION_FILTER) {
        begin_prompt(MODE_FILTER, filter);
    } else if (id == ACTION_NEW_DIR || id == ACTION_NEW_FILE) {
        begin_prompt(id == ACTION_NEW_DIR ? MODE_NEW_DIR : MODE_NEW_FILE, "");
    } else if (id == ACTION_COPY || id == ACTION_CUT) {
        copy_selection(id == ACTION_CUT);
    } else if (id == ACTION_OPEN) {
        enter_selected();
    } else if (selected < count) {
        char path[PATH_CAP];
        join_path(entries[selected].file.name, path);
        if (id == ACTION_OPEN_WITH) {
            choose_document(path);
        } else if (id == ACTION_DELETE) {
            begin_prompt(MODE_DELETE, "");
        } else if (id == ACTION_RENAME) {
            begin_prompt(MODE_RENAME, entries[selected].file.name);
        } else if (id == ACTION_EDIT &&
                   entries[selected].file.type == CIEL_DIRENT_FILE) {
            int result = ciel_launch_default("text_editor", path);
            if (result < 0)
                set_notice(ciel_launch_message(result));
        }
    }
}

static void file_menu(const ciel_gui_event_t *event)
{
    if (mode == MODE_CHOOSER) {
        int action = ciel_chooser_event(&chooser, &ui, event);
        if (action == CIEL_CHOOSING)
            return;
        mode = MODE_BROWSE;
        ui.dirty = true;
        if (action == CIEL_CANCEL)
            return;
        if (action < 0) {
            set_notice(ciel_launch_message(action));
            return;
        }
        ciel_handler_t *choice = &chooser.items[chooser.selected];
        int result = ciel_open_with(chooser.key, choice->app.id);
        if (result < 0)
            set_notice(ciel_launch_message(result));
        else if (action == CIEL_REMEMBER &&
                 ciel_set_default(choice->kind, choice->key, choice->app.id))
            set_notice("Opened, but could not save the default");
        else
            set_notice(action == CIEL_REMEMBER ? "Default saved" : "");
        return;
    }
    if (event->type != CIEL_GUI_KEY && !(event->type == CIEL_GUI_MOUSE && event->code))
        return;
    mode = MODE_BROWSE;
    ui.dirty = true;
    int y = event->y - menu_y - 2;
    if (!(event->code & CIEL_GUI_MOUSE_LEFT) || event->type != CIEL_GUI_MOUSE ||
        event->x < menu_x || event->x >= menu_x + 156 || y < 0)
        return;
    if (y < 26)
        open_document(form);
    else if (y < 52)
        choose_document(form);
    else if (y < 78 && has_suffix(form, ".elf")) {
        const char *args[] = { form };
        int result = ciel_spawn(form, 1, args);
        if (result < 0)
            set_notice(ciel_launch_message(result));
    }
}

static void scroll_list(int amount)
{
    int max = (int)(preview ? preview_count : count) - (int)visible_rows();
    int next = (int)scroll + amount;
    if (!preview && amount > 0 && more && (int)scroll >= max)
        turn_page(true);
    else if (!preview && amount < 0 && page && !scroll)
        turn_page(false);
    else {
        if (next > max)
            next = max;
        scroll = next < 0 ? 0 : (unsigned)next;
        if (!preview && (selected < scroll || selected >= scroll + visible_rows()))
            selected = scroll;
    }
    ui.dirty = true;
}

static void toolbar_click(int x)
{
    int end = address_end(ui.width);
    if (x < 104) {
        static const unsigned actions[] = {ACTION_BACK, ACTION_FORWARD, ACTION_UP};
        if (x >= 4 && x < 4 + BUTTON * 3)
            on_action(&ui, actions[(x - 4) / BUTTON], NULL);
    } else if (x >= 111 && x < ADDRESS_X)
        on_action(&ui, ACTION_HOME, NULL);
    else if (x >= ADDRESS_X && x < end) {
        if (x < end - 41)
            on_action(&ui, ACTION_LOCATION, NULL);
        else {
            mode = MODE_HISTORY;
            history_pick = history_count - 1;
            ui.dirty = true;
        }
    } else if (ui.width >= 410 && x >= end + 18 && x < end + 18 + 3 * BUTTON) {
        static const unsigned tools[] = {ACTION_REFRESH, ACTION_NEW_DIR, ACTION_FILTER};
        on_action(&ui, tools[(x - end - 18) / BUTTON], NULL);
    } else if (ui.width >= 410 && x >= (int)ui.width - 44)
        on_action(&ui, browser.simple ? ACTION_DETAILS : ACTION_LIST, NULL);
}

static void history_event(const ciel_gui_event_t *event)
{
    bool open = false;
    if (event->type == CIEL_GUI_MOUSE && event->code) {
        int dy = event->y - (BAR + TOOLBAR - 6);
        if (event->x >= ADDRESS_X && event->x < address_end(ui.width) &&
            dy >= 0 && dy < history_rows() * ROW_H && (event->code & CIEL_GUI_MOUSE_LEFT)) {
            history_pick = history_count - 1 - dy / ROW_H;
            open = true;
        }
        mode = MODE_BROWSE;
    } else if (event->type == CIEL_GUI_BLUR)
        mode = MODE_BROWSE;
    else if (event->type == CIEL_GUI_KEY) {
        if (event->code == CIEL_KEY_ESCAPE)
            mode = MODE_BROWSE;
        if (event->code == CIEL_KEY_UP && history_pick + 1 < history_count)
            history_pick++;
        if (event->code == CIEL_KEY_DOWN && history_count - history_pick < (unsigned)history_rows())
            history_pick--;
        open = event->code == CIEL_KEY_ENTER;
    } else
        return;
    if (open) {
        mode = MODE_BROWSE;
        history_at = history_pick;
        navigate(history[history_at], false);
    }
    ui.dirty = true;
}

static void mouse(const ciel_gui_event_t *e)
{
    int x = e->x, y = e->y, w = ui.width, h = ui.height;
    if (e->ch) {
        if (x < sidebar_width(w) && y >= LIST_Y && y < h - STATUS_H) {
            int limit = sidebar_limit(&browser, w, h);
            if ((int32_t)e->ch > 0 && browser.place_scroll)
                browser.place_scroll--;
            else if ((int32_t)e->ch < 0 && browser.place_scroll + 1 < browser.place_count &&
                     place_y(&browser, browser.place_count) > limit)
                browser.place_scroll++;
            ui.dirty = true;
            return;
        }
        scroll_list((int32_t)e->ch > 0 ? -3 : 3);
        return;
    }
    bool left = e->code & CIEL_GUI_MOUSE_LEFT;
    if (!left && !(e->code & CIEL_GUI_MOUSE_RIGHT))
        return;
    if (y < BAR || y >= h - STATUS_H)
        return;
    if (y < BAR + TOOLBAR) {
        if (left)
            toolbar_click(x);
        return;
    }
    if (x < sidebar_width(w)) {
        if (!left)
            return;
        if (y < LIST_Y)
            on_action(&ui, x < sidebar_width(w) / 2 ? ACTION_PLACES : ACTION_TREE, NULL);
        else {
            int limit = sidebar_limit(&browser, w, h);
            for (int i = browser.place_scroll; i < browser.place_count; i++) {
                int top = place_y(&browser, i);
                if (top + ROW_H <= limit && y >= top && y < top + ROW_H) {
                    open_place(i);
                    break;
                }
            }
        }
        return;
    }
    if (x >= w - TRACK) {
        if (!left)
            return;
        if (y < BAR + TOOLBAR + TRACK)
            scroll_list(-1);
        else if (y >= h - STATUS_H - TRACK)
            scroll_list(1);
        else {
            int track = h - STATUS_H - BAR - TOOLBAR - 2 * TRACK;
            int total = preview ? preview_count : count;
            if (track > 0)
                scroll_list((y - BAR - TOOLBAR - TRACK) * total / track -
                            (int)visible_rows() / 2 - (int)scroll);
        }
        return;
    }
    if (preview)
        return;
    if (y < LIST_Y) {
        if (!left || !count)
            return;
        for (int i = 0; i < COL_END; i++) {
            if (x >= column_x(w, i + 1, browser.simple))
                continue;
            char name[CIEL_NAME_MAX];
            ciel_strlcpy(name, entries[selected].file.name, sizeof(name));
            browser.descending = browser.sort == i && !browser.descending;
            browser.sort = i;
            sort_page();
            for (unsigned j = 0; j < count; j++)
                if (!strcmp(name, entries[j].file.name))
                    selected = j;
            last_click = MAX_ENTRIES;
            ui.dirty = true;
            break;
        }
        return;
    }
    unsigned row = (y - LIST_Y) / ROW_H, index = row + scroll;
    if (row >= visible_rows() || index >= count) {
        last_click = MAX_ENTRIES;
        return;
    }
    selected = index;
    notice[0] = 0;
    ui.dirty = true;
    if (!left) {
        dragging = 0;
        last_click = MAX_ENTRIES;
        if (entries[index].file.type == CIEL_DIRENT_FILE) {
            join_path(entries[index].file.name, form);
            menu_x = x + 156 > w ? w - 156 : x;
            menu_y = y + 82 > h ? h - 82 : y;
            mode = MODE_CONTEXT;
        }
        return;
    }
    ciel_load_info_t clock;
    unsigned now = ciel_loadinfo(&clock) == 0 ? clock.uptime_ms : 0;
    if (last_click == index && now && now - last_click_ms < 450) {
        last_click = MAX_ENTRIES;
        dragging = 0;
        enter_selected();
    } else {
        last_click = drag_source = index;
        last_click_ms = now;
        dragging = 1;
        drag_moved = 0;
    }
}

int main(int argc, char **argv)
{
    if (ciel_path(CIEL_PATH_HOME, NULL, home, sizeof(home)) < 0 ||
        ciel_path(CIEL_PATH_VOLUMES, NULL, volumes, sizeof(volumes)) < 0)
        return 1;
    ciel_strlcpy(cwd, home, sizeof(cwd));
    ciel_dirent_t directory;
    if (argc > 1 && ciel_path(CIEL_PATH_CWD, argv[1], cwd, sizeof(cwd)) < 0)
        return 1;
    if (ciel_stat(cwd, &directory) != 1 || directory.type != CIEL_DIRENT_DIR)
        ciel_strlcpy(cwd, "/", sizeof(cwd));
    history_count = 1;
    ciel_strlcpy(history[0], cwd, PATH_CAP);
    bool full_size = ciel_widget_roomy();
    if (ciel_widget_open(&ui, "File Explorer",
                          full_size ? 768 : 554,
                          full_size ? 568 : 378) < 0)
        return 1;
    ui.on_action = on_action;
    ui.on_paint = paint;
    browser.sort = -1;
    if (ciel_widget_menus(&ui, menus, sizeof(menus) / sizeof(menus[0])) < 0)
        return 1;
    refresh();
    if (flush() < 0) {
        ciel_widget_close(&ui);
        return 1;
    }
    ciel_gui_event_t event;
    while (!closing) {
        unsigned ready;
        int next = ciel_widget_next(&ui, watch, &ready, &event);
        if (next < 0)
            break;
        if (ready) {
            directory_changed(ready);
            if (flush() < 0)
                break;
        }
        if (!next)
            continue;
        if (event.type == CIEL_GUI_CLOSE)
            break;
        if (event.type == CIEL_GUI_BLUR || event.type == CIEL_GUI_KEY) {
            last_click = MAX_ENTRIES;
            dragging = 0;
        }
        if (event.type == CIEL_GUI_BLUR && mode == MODE_CONTEXT) {
            mode = MODE_BROWSE;
            ui.dirty = true;
        }
        if (mode == MODE_LOCATION && event.type == CIEL_GUI_MOUSE && event.code &&
            (event.y < BAR || event.y >= BAR + TOOLBAR ||
             event.x < ADDRESS_X || event.x >= address_end(ui.width) - 41)) {
            mode = MODE_BROWSE;
            ui.dirty = true;
        }
        if (event.type == CIEL_GUI_CHILD_EXIT) {
            ciel_wait(event.code, 0);
            if (watch < 0 && !preview)
                refresh();
        }
        if (mode == MODE_HELP || mode == MODE_HISTORY) {
            if (mode == MODE_HISTORY)
                history_event(&event);
            else if (mode == MODE_HELP && (event.type == CIEL_GUI_KEY ||
                     (event.type == CIEL_GUI_MOUSE && event.code))) {
                mode = MODE_BROWSE;
                ui.dirty = true;
            }
            if (flush() < 0)
                break;
            continue;
        }
        if (event.type == CIEL_GUI_HANDLERS_CHANGED && mode == MODE_CHOOSER) {
            mode = MODE_BROWSE;
            set_notice("Applications changed. Choose again.");
        }
        if (mode == MODE_BROWSE && ciel_widget_event(&ui, &event)) {
            if (flush() < 0)
                break;
            continue;
        }
        if (mode == MODE_CHOOSER || mode == MODE_CONTEXT) {
            file_menu(&event);
            if (flush() < 0)
                break;
            continue;
        }
        if (event.type == CIEL_GUI_MOUSE && mode == MODE_BROWSE)
            mouse(&event);
        if (event.type == CIEL_GUI_MOUSE && dragging &&
            (event.mods & CIEL_GUI_MOUSE_LEFT) && !event.code)
            drag_moved = 1;
        if (event.type == CIEL_GUI_MOUSE && dragging &&
            (event.mods >> 8 & CIEL_GUI_MOUSE_LEFT)) {
            dragging = 0;
            int sidebar = sidebar_width(ui.width);
            if (drag_moved && !preview && drag_source < count &&
                event.x >= sidebar && event.x < (int)ui.width - TRACK &&
                event.y >= LIST_Y &&
                event.y < (int)ui.height - STATUS_H) {
                unsigned target = scroll +
                    (event.y - LIST_Y) / ROW_H;
                if (target < count && target != drag_source &&
                    entries[target].file.type == CIEL_DIRENT_DIR) {
                    char source[PATH_CAP], destination[PATH_CAP];
                    join_path(entries[drag_source].file.name, source);
                    join_path(entries[target].file.name, destination);
                    size_t len = strlen(destination);
                    if (len && len + 1 + strlen(entries[drag_source].file.name) <
                        sizeof(destination)) {
                        destination[len++] = '/';
                        ciel_strlcpy(destination + len,
                                      entries[drag_source].file.name,
                                      sizeof(destination) - len);
                        if (ciel_rename(source, destination) == 0) {
                            refresh();
                            set_notice("Moved into folder");
                        } else
                            set_notice("Move failed (destination exists)");
                    }
                }
            }
        }
        if (event.type == CIEL_GUI_KEY) {
            if (mode != MODE_BROWSE) {
                if (event.code == CIEL_KEY_ESCAPE) {
                    mode = MODE_BROWSE;
                    ui.dirty = true;
                } else if (event.code == CIEL_KEY_ENTER) {
                    finish_prompt();
                } else if (mode != MODE_DELETE) {
                    size_t length = strlen(form);
                    if ((event.mods & CIEL_MOD_CTRL) &&
                        (event.ch == 'a' || event.ch == 'A'))
                        form[0] = '\0';
                    else if (event.code == CIEL_KEY_BACKSPACE && length)
                        form[length - 1] = '\0';
                    else if (event.ch >= 32 && event.ch < 127 &&
                             length + 1 < sizeof(form)) {
                        form[length] = (char)event.ch;
                        form[length + 1] = '\0';
                    }
                    if (mode == MODE_LOCATION)
                        ui.dirty_header = BAR + TOOLBAR;
                    else
                        ui.dirty = true;
                }
                if (flush() < 0)
                    break;
                continue;
            }
            if (event.mods & CIEL_MOD_CTRL) {
                if (!preview && event.code == CIEL_KEY_ENTER && selected < count &&
                    entries[selected].file.type == CIEL_DIRENT_DIR) {
                    char path[PATH_CAP];
                    join_path(entries[selected].file.name, path);
                    navigate(path, true);
                } else if (!preview && (event.ch == 'o' || event.ch == 'O') && selected < count &&
                           entries[selected].file.type == CIEL_DIRENT_FILE) {
                    join_path(entries[selected].file.name, form);
                    choose_document(form);
                } else if (event.ch == 'l' || event.ch == 'L')
                    on_action(&ui, ACTION_LOCATION, NULL);
                else if (event.ch == 'f' || event.ch == 'F')
                    on_action(&ui, ACTION_FILTER, NULL);
                else if (!preview && (event.ch == 'h' || event.ch == 'H'))
                    on_action(&ui, ACTION_HIDDEN, NULL);
                else if (event.ch == 'c' || event.ch == 'C')
                    on_action(&ui, ACTION_COPY, NULL);
                else if (event.ch == 'x' || event.ch == 'X')
                    on_action(&ui, ACTION_CUT, NULL);
                else if (event.ch == 'v' || event.ch == 'V')
                    on_action(&ui, ACTION_PASTE, NULL);
                else if (event.ch == 'n' || event.ch == 'N')
                    on_action(&ui, ACTION_NEW_DIR, NULL);
                else if (event.ch == 't' || event.ch == 'T')
                    on_action(&ui, ACTION_NEW_FILE, NULL);
                ui.dirty = true;
                if (flush() < 0)
                    break;
                continue;
            }
            if (event.code == CIEL_KEY_ESCAPE) {
                if (!preview && *filter) {
                    filter[0] = 0;
                    page = selected = scroll = 0;
                    refresh();
                } else if (!preview)
                    break;
                else
                    on_action(&ui, ACTION_UP, NULL);
            } else if (event.code == CIEL_KEY_BACKSPACE) {
                on_action(&ui, ACTION_UP, NULL);
            } else if (!preview && event.code == CIEL_KEY_DELETE) {
                on_action(&ui, ACTION_DELETE, NULL);
            } else if (!preview && event.code == CIEL_KEY_F2) {
                on_action(&ui, ACTION_RENAME, NULL);
            } else if (event.code == CIEL_KEY_F5) {
                on_action(&ui, ACTION_REFRESH, NULL);
            } else if (!preview && (event.ch == 'e' || event.ch == 'E')) {
                on_action(&ui, ACTION_EDIT, NULL);
            } else if (event.ch == 'r' || event.ch == 'R') {
                on_action(&ui, ACTION_REFRESH, NULL);
            } else {
                if (!preview && more && selected + 1 == count &&
                    (event.code == CIEL_KEY_DOWN || event.code == CIEL_KEY_PAGEDOWN)) {
                    turn_page(true);
                } else if (!preview && page && !selected &&
                           (event.code == CIEL_KEY_UP || event.code == CIEL_KEY_PAGEUP)) {
                    turn_page(false);
                } else if (!preview && event.code == CIEL_KEY_UP && selected)
                    selected--;
                else if (!preview && event.code == CIEL_KEY_DOWN &&
                         selected + 1 < count)
                    selected++;
                else if (!preview && event.code == CIEL_KEY_PAGEUP)
                    selected = selected > visible_rows() ?
                               selected - visible_rows() : 0;
                else if (!preview && event.code == CIEL_KEY_PAGEDOWN)
                    selected = count ?
                        (selected + visible_rows() < count ?
                         selected + visible_rows() : count - 1) : 0;
                else if (!preview && event.code == CIEL_KEY_HOME)
                    selected = 0;
                else if (!preview && event.code == CIEL_KEY_END && count)
                    selected = count - 1;
                else if (!preview && event.code == CIEL_KEY_ENTER)
                    enter_selected();
                if (selected < scroll)
                    scroll = selected;
                else if (selected >= scroll + visible_rows())
                    scroll = selected - visible_rows() + 1;
                ui.dirty = true;
            }
        }
        if (flush() < 0)
            break;
    }
    close_directory();
    if (watch >= 0)
        ciel_close(watch);
    ciel_widget_close(&ui);
    return 0;
}
