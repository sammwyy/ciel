#include <ciel/chooser.h>
#include <ciel/string.h>
#include <ciel/widgets.h>

#define PATH_CAP CIEL_PATH_MAX
#define MAX_ENTRIES 64
#define MAX_PREVIEW_LINES 20
#define TOOLBAR_H 28
#define PATHBAR_H 24
#define STATUS_H 22
#define SIDEBAR_W 148
#define ROW_H 20

enum {
    ACTION_OPEN = 1, ACTION_UP, ACTION_EDIT, ACTION_DELETE, ACTION_REFRESH,
    ACTION_BACK, ACTION_FORWARD, ACTION_HOME, ACTION_NEW_DIR,
    ACTION_NEW_FILE, ACTION_RENAME, ACTION_COPY, ACTION_CUT, ACTION_PASTE,
};
enum { MODE_BROWSE, MODE_NEW_DIR, MODE_NEW_FILE, MODE_RENAME,
       MODE_DELETE, MODE_LOCATION, MODE_CONTEXT, MODE_CHOOSER };

static ciel_widget_view_t ui;
static char cwd[PATH_CAP], home[PATH_CAP], volumes[PATH_CAP];
static bool show_hidden;
static ciel_dirent_t first_page[MAX_ENTRIES], pending;
static ciel_dirent_t *entries = first_page, *cached;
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

static bool has_suffix(const char *name, const char *suffix)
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

static const char *file_icon(const char *name)
{
    static const struct {
        const char *suffix, *icon;
    } types[] = {
        { ".txt", "text" }, { ".md", "text" }, { ".c", "text" },
        { ".h", "text" }, { ".log", "text" }, { ".conf", "text" },
        { ".bmp", "image_file" }, { ".png", "image_file" },
        { ".jpg", "image_file" }, { ".jpeg", "image_file" },
        { ".webp", "image_file" }, { ".wav", "audio_file" },
        { ".ogg", "audio_file" }, { ".elf", "app" }, { ".so", "chip" },
    };
    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++)
        if (has_suffix(name, types[i].suffix))
            return types[i].icon;
    return "file";
}

static const char *const toolbar_icons[] = {
    "back", "forward", "up", "home", "new_folder", "new",
    "rename", "delete", "copy", "paste", "refresh",
};

static void join_path(const char *name, char path[PATH_CAP])
{
    if (ciel_path_join(cwd, name, path, PATH_CAP) < 0)
        path[0] = 0;
}

static bool bundle_info(unsigned index, ciel_app_info_t *app)
{
    if (index >= count || entries[index].type != CIEL_DIRENT_DIR ||
        !has_suffix(entries[index].name, ".app"))
        return false;
    char path[PATH_CAP];
    join_path(entries[index].name, path);
    return ciel_app_info(path, app) == 0;
}

static unsigned sidebar_rows(void)
{
    int available = (int)ui.height - TOOLBAR_H - PATHBAR_H - STATUS_H - 94;
    unsigned rows = available > 0 ? (unsigned)available / ROW_H : 0;
    return rows < home_count ? rows : home_count;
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

static void read_page(unsigned skip, bool resume)
{
    last_click = MAX_ENTRIES;
    count = 0;
    more = false;
    if (resume)
        entries[count++] = pending;
    int result = directory;
    while (directory >= 0) {
        ciel_dirent_t entry;
        result = ciel_readdir(directory, &entry);
        if (result != 1)
            break;
        if (!show_hidden && entry.name[0] == '.')
            continue;
        if (skip) {
            skip--;
            continue;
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
    ui.dirty = true;
}

static void refresh(void)
{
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
        ciel_dirent_t *old = entries;
        entries = cached;
        cached = old;
        ui.dirty = true;
    } else if (forward && directory >= 0) {
        if (!cached)
            cached = ciel_resize_arena(sizeof(first_page));
        if (cached) {
            ciel_dirent_t *old = entries;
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
    join_path(entries[selected].name, path);
    if (entries[selected].type == CIEL_DIRENT_DIR) {
        ciel_app_info_t app;
        if (bundle_info(selected, &app) && app.graphical) {
            int result = ciel_app_launch(app.id, NULL);
            if (result < 0)
                set_notice(ciel_launch_message(result));
            return;
        }
        navigate(path, true);
    } else
        open_document(path);
}

static unsigned visible_rows(void)
{
    int usable = (int)ui.height - TOOLBAR_H - PATHBAR_H - STATUS_H;
    return (unsigned)(usable > ROW_H ? usable / ROW_H : 1);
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
        ciel_strlcpy(name, entries[selected].name, sizeof(name));
    refresh();
    for (unsigned i = 0; i < count; i++)
        if (!strcmp(entries[i].name, name)) {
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

static void draw_tree_box(ciel_canvas_t *canvas, int cx, int cy)
{
    ciel_canvas_fill(canvas, cx - 4, cy - 4, 9, 9, 0xffffffu);
    ciel_canvas_frame(canvas, cx - 4, cy - 4, 9, 9, 0x8ea2beu);
    ciel_canvas_fill(canvas, cx - 2, cy, 5, 1, 0x3b4d68u);
}

static void paint(ciel_widget_view_t *view, ciel_canvas_t *canvas,
                  void *context)
{
    (void)context;
    const ciel_gui_theme_t *theme = &view->theme;
    int w = (int)view->width, h = (int)view->height;
    int list_y = TOOLBAR_H + PATHBAR_H;
    int list_h = h - list_y - STATUS_H;
    int sidebar = w > 360 ? SIDEBAR_W : w / 3;
    int list_w = w - sidebar;
    ciel_canvas_fill(canvas, 0, 0, w, h, theme->background);

    /* Clean glossy early-2000s toolbar with floating icons & group dividers */
    ciel_canvas_gradient(canvas, 0, 0, w, TOOLBAR_H, 0xf6f9fdu, 0xd8e3f2u);
    ciel_canvas_fill(canvas, 0, 0, w, 1, 0xffffffu);
    ciel_canvas_fill(canvas, 0, TOOLBAR_H - 1, w, 1, 0x9eb2ccu);
    for (unsigned i = 0; i < sizeof(toolbar_icons) / sizeof(toolbar_icons[0]); i++) {
        int x = 4 + (int)i * 29;
        if (x + 26 > w - 4)
            break;
        ciel_canvas_icon(canvas, toolbar_icons[i], x + 5, 6, 16);
        if (i == 3 || i == 5 || i == 9) {
            ciel_canvas_fill(canvas, x + 27, 5, 1, 18, 0x9cb0cbu);
            ciel_canvas_fill(canvas, x + 28, 5, 1, 18, 0xf8fbffu);
        }
    }
    ciel_canvas_gradient(canvas, 0, TOOLBAR_H, w, PATHBAR_H, 0xe8eff8u, 0xdce5f2u);
    ciel_canvas_fill(canvas, 0, TOOLBAR_H, w, 1, 0xf8fbffu);
    ciel_canvas_fill(canvas, 0, list_y - 1, w, 1, 0x9eb2ccu);
    ciel_canvas_text(canvas, 8, TOOLBAR_H + 4, 76, "Location:",
                      theme->foreground);
    int path_w = w > 490 ? 290 : w - 188;
    if (path_w < 36)
        path_w = 36;
    ciel_canvas_fill(canvas, 84, TOOLBAR_H + 3, path_w, 18, 0xffffffu);
    ciel_canvas_frame(canvas, 84, TOOLBAR_H + 3, path_w, 18, 0x8ea4c2u);
    ciel_canvas_fill(canvas, 85, TOOLBAR_H + 4, path_w - 2, 1, 0xdce6f4u);
    ciel_canvas_text(canvas, 90, TOOLBAR_H + 4, path_w - 28,
                      preview ? preview_path : cwd, theme->foreground);
    if (path_w > 60)
        ciel_canvas_icon(canvas, "folder", 84 + path_w - 19, TOOLBAR_H + 4, 16);
    char summary[28];
    if (!preview && (page || more)) {
        ciel_strlcpy(summary, "Page ", sizeof(summary));
        ciel_u32(summary + 5, page + 1);
        if (more)
            ciel_strlcpy(summary + strlen(summary), " +", sizeof(summary) - strlen(summary));
    } else {
        unsigned total = preview ? preview_count : count;
        ciel_u32(summary, total);
        const char *unit = preview ? (total == 1 ? " line" : " lines") :
                                    (total == 1 ? " entry" : " entries");
        ciel_strlcpy(summary + strlen(summary), unit, sizeof(summary) - strlen(summary));
    }
    ciel_canvas_text(canvas, 96 + path_w, TOOLBAR_H + 4,
                      w - path_w - 100, summary, theme->muted);

    ciel_canvas_fill(canvas, 0, list_y, sidebar, list_h, 0xffffffu);
    ciel_canvas_fill(canvas, sidebar, list_y, list_w, list_h, 0xffffffu);
    ciel_canvas_fill(canvas, sidebar, list_y, 1, list_h, 0xb0c0d8u);
    ciel_canvas_fill(canvas, sidebar + 1, list_y, 1, list_h, 0xf2f6fcu);

    bool at_home = strcmp(cwd, home) == 0;
    draw_tree_box(canvas, 11, list_y + 14);
    if (at_home) {
        ciel_canvas_gradient(canvas, 20, list_y + 5, sidebar - 24, 18,
                             0x5586deu, 0x3b6ac2u);
        ciel_canvas_frame(canvas, 20, list_y + 5, sidebar - 24, 18, 0x2f57a2u);
    }
    ciel_canvas_icon(canvas, "home", 22, list_y + 6, 16);
    ciel_canvas_text(canvas, 42, list_y + 7, sidebar - 46,
                      "Home Folder", at_home ? 0xffffffu : theme->foreground);
    int tree_y = list_y + 28;
    for (unsigned i = 0; i < sidebar_rows();
         i++, tree_y += ROW_H) {
        int cy = tree_y + 8;
        int line_top = i == 0 ? list_y + 19 : tree_y - ROW_H + 8;
        for (int dy = line_top; dy <= cy; dy += 2)
            ciel_canvas_fill(canvas, 11, dy, 1, 1, 0x9eb0c8u);
        for (int dx = 12; dx <= 25; dx += 2)
            ciel_canvas_fill(canvas, dx, cy, 1, 1, 0x9eb0c8u);
        char sub[PATH_CAP];
        ciel_path_join(home, home_dirs[i].name, sub, sizeof(sub));
        bool cur = strcmp(cwd, sub) == 0;
        if (cur) {
            ciel_canvas_gradient(canvas, 26, tree_y - 1, sidebar - 30, 18,
                                 0x5586deu, 0x3b6ac2u);
            ciel_canvas_frame(canvas, 26, tree_y - 1, sidebar - 30, 18,
                              0x2f57a2u);
        }
        ciel_canvas_icon(canvas, "folder", 28, tree_y, 16);
        ciel_canvas_text(canvas, 48, tree_y + 1, sidebar - 52,
                          home_dirs[i].name,
                          cur ? 0xffffffu : theme->foreground);
    }
    int drive_y = tree_y + 10;
    draw_tree_box(canvas, 11, drive_y + 14);
    ciel_canvas_icon(canvas, "drive", 22, drive_y + 6, 16);
    ciel_canvas_text(canvas, 42, drive_y + 8, sidebar - 46,
                      "Volumes", theme->foreground);
    for (unsigned i = 0; i < mount_count; i++) {
        int y = drive_y + 30 + (int)i * ROW_H;
        if (y + 16 > h - STATUS_H)
            break;
        ciel_canvas_icon(canvas, "drive", 28, y, 16);
        ciel_canvas_text(canvas, 48, y + 1, sidebar - 52, mounts[i], theme->foreground);
    }

    unsigned rows = visible_rows();
    unsigned total = preview ? preview_count : count;
    if (!preview) {
        if (selected < scroll)
            scroll = selected;
        if (selected >= scroll + rows)
            scroll = selected - rows + 1;
    }
    for (unsigned row = 0; row < rows && row + scroll < total; row++) {
        unsigned index = row + scroll;
        int y = list_y + (int)row * ROW_H;
        if (y + ROW_H > h - STATUS_H)
            break;
        if (!preview && index == selected) {
            ciel_canvas_gradient(canvas, sidebar + 1, y, list_w - 2,
                                 ROW_H, 0x5586deu, 0x3b6ac2u);
            ciel_canvas_frame(canvas, sidebar + 1, y, list_w - 2,
                              ROW_H, 0x2f57a2u);
        } else {
            ciel_canvas_fill(canvas, sidebar + 1, y + ROW_H - 1,
                              list_w - 2, 1, 0xedf1f8u);
        }
        if (preview) {
            ciel_canvas_text(canvas, sidebar + 12, y + 2, list_w - 20,
                              preview_lines[index], theme->foreground);
            continue;
        }
        bool dir = entries[index].type == CIEL_DIRENT_DIR;
        ciel_app_info_t app;
        bool bundle = bundle_info(index, &app);
        ciel_canvas_icon(canvas, bundle ? app.icon : dir ? "folder" : file_icon(entries[index].name),
                          sidebar + 5, y + 2, 16);
        ciel_canvas_text(canvas, sidebar + 26, y + 2, list_w - 142,
                          bundle ? app.name : entries[index].name,
                          index == selected ? 0xffffffu :
                          (dir ? 0x1b3c72u : theme->foreground));
        char detail[24];
        if (dir)
            ciel_strlcpy(detail, bundle ? "application" : "folder", sizeof(detail));
        else {
            bool large = entries[index].size > 0xffffffffu;
            ciel_u32(detail, large ? entries[index].size >> 30 : entries[index].size);
            ciel_strlcpy(detail + strlen(detail), large ? " GiB" : " B",
                          sizeof(detail) - strlen(detail));
        }
        if (list_w >= 280)
            ciel_canvas_text(canvas, w - 99, y + 2, 96, detail,
                              index == selected ? 0xe5edf6u : theme->muted);
    }
    if (list_w >= 280)
        ciel_canvas_fill(canvas, w - 108, list_y, 1, list_h, 0xdbe4f0u);
    ciel_canvas_gradient(canvas, 0, h - STATUS_H, w, STATUS_H,
                         0xe6edf7u, 0xd2deeeu);
    ciel_canvas_fill(canvas, 0, h - STATUS_H, w, 1, 0x9eb2ccu);
    ciel_canvas_fill(canvas, 0, h - STATUS_H + 1, w, 1, 0xf8fbffu);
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
    } else if (mode == MODE_DELETE) {
        ciel_canvas_text(canvas, 8, h - STATUS_H + 4, w - 16,
                          "Delete selected item? Enter yes / Esc cancel",
                          theme->danger);
    } else if (mode != MODE_BROWSE) {
        const char *label = mode == MODE_NEW_DIR ? "New folder: " :
                            mode == MODE_NEW_FILE ? "New file: " :
                            mode == MODE_RENAME ? "Rename: " : "Go to: ";
        ciel_canvas_text(canvas, 8, h - STATUS_H + 4, 100, label,
                          theme->foreground);
        ciel_canvas_text(canvas, 8 + (int)strlen(label) * 8,
                          h - STATUS_H + 4, w - 22 - (int)strlen(label) * 8,
                          form, theme->foreground);
    } else {
        ciel_canvas_text(canvas, 8, h - STATUS_H + 4, w - 16,
                          notice[0] ? notice :
                          preview ? "Esc or Up: return to directory" :
                          "Enter open  Ctrl+O open with  Ctrl+H hidden",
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
    if (action == MODE_LOCATION) {
        join_path(form, path);
        navigate(path, true);
        return;
    }
    if (action == MODE_DELETE) {
        if (selected < count) {
            join_path(entries[selected].name, path);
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
    if (!form[0] || strlen(form) >= sizeof(entries[0].name) ||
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
        join_path(entries[selected].name, source);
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
    join_path(entries[selected].name, path);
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
    (void)view;
    (void)context;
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
        if (preview)
            preview = 0;
        else {
            char path[PATH_CAP];
            ciel_strlcpy(path, cwd, sizeof(path));
            parent(path);
            navigate(path, true);
        }
        selected = scroll = 0;
        refresh();
    } else if (id == ACTION_REFRESH) {
        if (preview)
            render_preview();
        else
            refresh();
    } else if (id == ACTION_PASTE) {
        paste();
    } else if (preview) {
        return;
    } else if (id == ACTION_NEW_DIR || id == ACTION_NEW_FILE) {
        begin_prompt(id == ACTION_NEW_DIR ? MODE_NEW_DIR : MODE_NEW_FILE, "");
    } else if (id == ACTION_COPY || id == ACTION_CUT) {
        copy_selection(id == ACTION_CUT);
    } else if (id == ACTION_OPEN) {
        enter_selected();
    } else if (selected < count) {
        char path[PATH_CAP];
        join_path(entries[selected].name, path);
        if (id == ACTION_DELETE) {
            begin_prompt(MODE_DELETE, "");
        } else if (id == ACTION_RENAME) {
            begin_prompt(MODE_RENAME, entries[selected].name);
        } else if (id == ACTION_EDIT &&
                   entries[selected].type == CIEL_DIRENT_FILE) {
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
                          full_size ? 700 : 480,
                          full_size ? 430 : 310) < 0)
        return 1;
    ui.on_action = on_action;
    ui.on_paint = paint;
    refresh();
    if (ciel_widget_flush(&ui) < 0) {
        ciel_widget_close(&ui);
        return 1;
    }
    ciel_gui_event_t event;
    for (;;) {
        unsigned ready;
        int next = ciel_widget_next(&ui, watch, &ready, &event);
        if (next < 0)
            break;
        if (ready) {
            directory_changed(ready);
            if (ciel_widget_flush(&ui) < 0)
                break;
        }
        if (!next)
            continue;
        if (event.type == CIEL_GUI_CLOSE)
            break;
        if (event.type == CIEL_GUI_HANDLERS_CHANGED && mode == MODE_CHOOSER) {
            mode = MODE_BROWSE;
            set_notice("Applications changed. Choose again.");
        }
        if (event.type == CIEL_GUI_CHILD_EXIT) {
            ciel_wait(event.code, 0);
            if (watch < 0 && !preview)
                refresh();
        }
        if (mode == MODE_CHOOSER || mode == MODE_CONTEXT) {
            file_menu(&event);
            if (ciel_widget_flush(&ui) < 0)
                break;
            continue;
        }
        if (event.type == CIEL_GUI_MOUSE && mode == MODE_BROWSE && !preview &&
            (event.code & CIEL_GUI_MOUSE_RIGHT) &&
            event.x >= (int)(ui.width > 360 ? SIDEBAR_W : ui.width / 3) &&
            event.y >= TOOLBAR_H + PATHBAR_H && event.y < (int)ui.height - STATUS_H) {
            unsigned index = scroll + (event.y - TOOLBAR_H - PATHBAR_H) / ROW_H;
            if (index < count && entries[index].type == CIEL_DIRENT_FILE) {
                selected = index;
                dragging = 0;
                last_click = MAX_ENTRIES;
                join_path(entries[index].name, form);
                menu_x = event.x + 156 > (int)ui.width ? (int)ui.width - 156 : event.x;
                menu_y = event.y + 82 > (int)ui.height ? (int)ui.height - 82 : event.y;
                mode = MODE_CONTEXT;
                ui.dirty = true;
            }
        }
        if (event.type == CIEL_GUI_MOUSE && (int32_t)event.ch) {
            int step = (int32_t)event.ch > 0 ? -3 : 3;
            int max = (int)(preview ? preview_count : count) -
                      (int)visible_rows();
            int next = (int)scroll + step;
            if (!preview && step > 0 && more && (int)scroll >= max)
                turn_page(true);
            else if (!preview && step < 0 && page && !scroll)
                turn_page(false);
            else {
                if (next < 0) next = 0;
                if (next > max) next = max > 0 ? max : 0;
                scroll = (unsigned)next;
                if (!preview && (selected < scroll || selected >= scroll + visible_rows()))
                    selected = scroll;
            }
            ui.dirty = true;
        }
        if (event.type == CIEL_GUI_MOUSE && mode == MODE_BROWSE &&
            (event.code & CIEL_GUI_MOUSE_LEFT)) {
            int sidebar = ui.width > 360 ? SIDEBAR_W : ui.width / 3;
            if (event.y >= 3 && event.y < TOOLBAR_H - 3 &&
                event.x >= 4 && event.x < 4 + 11 * 29) {
                int button = (event.x - 4) / 29;
                static const unsigned actions[] = {
                    ACTION_BACK, ACTION_FORWARD, ACTION_UP, ACTION_HOME,
                    ACTION_NEW_DIR, ACTION_NEW_FILE, ACTION_RENAME,
                    ACTION_DELETE, ACTION_COPY, ACTION_PASTE, ACTION_REFRESH,
                };
                on_action(&ui, actions[button], NULL);
            } else if (event.y >= TOOLBAR_H &&
                       event.y < TOOLBAR_H + PATHBAR_H &&
                       event.x >= 76) {
                begin_prompt(MODE_LOCATION, cwd);
            } else if (event.y >= TOOLBAR_H + PATHBAR_H &&
                       event.y < (int)ui.height - STATUS_H) {
                if (event.x < sidebar) {
                    int tree_y = TOOLBAR_H + PATHBAR_H + 28;
                    int drive_y = tree_y + (int)sidebar_rows() * ROW_H + 10;
                    char destination[PATH_CAP];
                    if (event.y < tree_y) {
                        navigate(home, true);
                    } else if (event.y < drive_y - 10) {
                        unsigned folder = (event.y - tree_y) / ROW_H;
                        ciel_path_join(home, home_dirs[folder].name, destination, sizeof(destination));
                        navigate(destination, true);
                    } else if (event.y < drive_y + 30) {
                        navigate(volumes, true);
                    } else {
                        unsigned i = (event.y - drive_y - 30) / ROW_H;
                        if (i < mount_count &&
                            !ciel_path_join(volumes, mounts[i], destination, sizeof(destination)))
                            navigate(destination, true);
                    }
                } else {
                    unsigned row = (event.y - TOOLBAR_H - PATHBAR_H) / ROW_H;
                    unsigned index = scroll + row;
                    if (!preview && index < count) {
                        ciel_system_info_t clock;
                        unsigned now = ciel_sysinfo(&clock) == 0 ?
                                       clock.uptime_ms : 0;
                        bool double_click = last_click == index && now &&
                            now - last_click_ms < 350;
                        selected = index;
                        last_click = index;
                        last_click_ms = now;
                        if (double_click) {
                            dragging = 0;
                            enter_selected();
                        } else {
                            dragging = 1;
                            drag_source = index;
                            drag_moved = 0;
                            ui.dirty = true;
                        }
                    }
                }
            }
        }
        if (event.type == CIEL_GUI_MOUSE && dragging &&
            (event.mods & CIEL_GUI_MOUSE_LEFT) && !event.code)
            drag_moved = 1;
        if (event.type == CIEL_GUI_MOUSE && dragging &&
            (event.mods >> 8 & CIEL_GUI_MOUSE_LEFT)) {
            dragging = 0;
            int sidebar = ui.width > 360 ? SIDEBAR_W : ui.width / 3;
            if (drag_moved && !preview && drag_source < count &&
                event.x >= sidebar &&
                event.y >= TOOLBAR_H + PATHBAR_H &&
                event.y < (int)ui.height - STATUS_H) {
                unsigned target = scroll +
                    (event.y - TOOLBAR_H - PATHBAR_H) / ROW_H;
                if (target < count && target != drag_source &&
                    entries[target].type == CIEL_DIRENT_DIR) {
                    char source[PATH_CAP], destination[PATH_CAP];
                    join_path(entries[drag_source].name, source);
                    join_path(entries[target].name, destination);
                    size_t len = strlen(destination);
                    if (len && len + 1 + strlen(entries[drag_source].name) <
                        sizeof(destination)) {
                        destination[len++] = '/';
                        ciel_strlcpy(destination + len,
                                      entries[drag_source].name,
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
                    ui.dirty = true;
                }
                if (ciel_widget_flush(&ui) < 0)
                    break;
                continue;
            }
            if (event.mods & CIEL_MOD_CTRL) {
                if (!preview && event.code == CIEL_KEY_ENTER && selected < count &&
                    entries[selected].type == CIEL_DIRENT_DIR) {
                    char path[PATH_CAP];
                    join_path(entries[selected].name, path);
                    navigate(path, true);
                } else if (!preview && (event.ch == 'o' || event.ch == 'O') && selected < count &&
                           entries[selected].type == CIEL_DIRENT_FILE) {
                    join_path(entries[selected].name, form);
                    choose_document(form);
                } else if (event.ch == 'h' || event.ch == 'H') {
                    show_hidden = !show_hidden;
                    page = selected = scroll = 0;
                    refresh();
                } else if (event.ch == 'c' || event.ch == 'C')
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
                if (ciel_widget_flush(&ui) < 0)
                    break;
                continue;
            }
            if (event.code == CIEL_KEY_ESCAPE) {
                if (!preview)
                    break;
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
        if (ciel_widget_flush(&ui) < 0)
            break;
    }
    close_directory();
    if (watch >= 0)
        ciel_close(watch);
    ciel_widget_close(&ui);
    return 0;
}
