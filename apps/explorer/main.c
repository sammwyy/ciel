#include <ciel/chooser.h>
#include <ciel/file_menu.h>
#include <ciel/runner.h>
#include <ciel/string.h>
#include <ciel/widgets.h>

#include "explorer.h"

enum {
    ACTION_UP = 1, ACTION_EDIT, ACTION_REFRESH, ACTION_BACK, ACTION_FORWARD, ACTION_HOME,
    ACTION_LOCATION, ACTION_FILTER, ACTION_SEARCH, ACTION_DETAILS, ACTION_ICONS, ACTION_LIST,
    ACTION_TREE, ACTION_PLACES, ACTION_HIDDEN, ACTION_VOLUMES, ACTION_DEFAULTS, ACTION_HELP,
    ACTION_CLOSE, ACTION_ROOT, ACTION_TERMINAL, ACTION_TRASH, ACTION_RESTORE, ACTION_EMPTY_TRASH,
    ACTION_NEW_TAB, ACTION_CLOSE_TAB,
    ACTION_OPEN = CIEL_FM_OPEN, ACTION_OPEN_WITH = CIEL_FM_CHOOSE, ACTION_RUN = CIEL_FM_RUN,
    ACTION_COPY = CIEL_FM_COPY, ACTION_CUT = CIEL_FM_CUT, ACTION_PASTE = CIEL_FM_PASTE,
    ACTION_NEW_DIR = CIEL_FM_NEW_DIR, ACTION_NEW_FILE = CIEL_FM_NEW_FILE,
    ACTION_RENAME = CIEL_FM_RENAME, ACTION_DELETE = CIEL_FM_DELETE,
    ACTION_PROPERTIES = CIEL_FM_PROPERTIES, ACTION_SHORTCUT = CIEL_FM_LINK,
};
enum { MODE_BROWSE, MODE_NEW_DIR, MODE_NEW_FILE, MODE_RENAME,
       MODE_DELETE, MODE_LOCATION, MODE_CHOOSER, MODE_FILTER, MODE_SEARCH,
       MODE_HISTORY, MODE_PROPERTIES };

#define ITEM(text, id) {.label = text, .action = ACTION_##id}
static ciel_menu_item_t file_items[] = {
    ITEM("New tab         Ctrl+T", NEW_TAB), ITEM("Close tab       Ctrl+W", CLOSE_TAB),
    ITEM("Open", OPEN), ITEM("Open with...", OPEN_WITH), ITEM("New folder", NEW_DIR),
    ITEM("New file", NEW_FILE), ITEM("Rename", RENAME), ITEM("Delete", DELETE),
    ITEM("Properties   Alt+Enter", PROPERTIES), ITEM("Create desktop link", SHORTCUT),
    ITEM("Close", CLOSE)
};
static ciel_menu_item_t edit_items[] = {
    ITEM("Cut", CUT), ITEM("Copy", COPY), ITEM("Paste", PASTE), ITEM("Edit as text", EDIT)
};
static ciel_menu_item_t view_items[] = {
    ITEM("Details         Ctrl+1", DETAILS), ITEM("Icons           Ctrl+2", ICONS),
    ITEM("List            Ctrl+3", LIST), ITEM("Places", PLACES),
    ITEM("Tree", TREE), ITEM("Show hidden     Ctrl+H", HIDDEN), ITEM("Refresh", REFRESH)
};
static ciel_menu_item_t go_items[] = {
    ITEM("Back", BACK), ITEM("Forward", FORWARD), ITEM("Up", UP),
    ITEM("Home", HOME), ITEM("Ciel (/)", ROOT), ITEM("Volumes", VOLUMES),
    ITEM("Location...", LOCATION)
};
static ciel_menu_item_t tools_items[] = {
    ITEM("Open Terminal here", TERMINAL),
    ITEM("Filter folder...      Ctrl+F", FILTER),
    ITEM("Search subfolders... Ctrl+Shift+F", SEARCH),
    ITEM("Default apps...", DEFAULTS),
    ITEM("Open Trash", TRASH), ITEM("Empty Trash", EMPTY_TRASH)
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
static const char *desktop_name;
static unsigned history_pick;
static char cwd[PATH_CAP], home[PATH_CAP], volumes[PATH_CAP], trash_dir[PATH_CAP];
static bool show_hidden;
static entry_t first_page[MAX_ENTRIES], pending;
_Static_assert(sizeof(first_page) + CIEL_GUI_IMAGE_WIDTH * CIEL_GUI_IMAGE_HEIGHT * 4
               <= CIEL_ARENA_MAX, "directory cache and thumbnail must fit together");
static entry_t *entries = first_page, *cached;
static int directory = -1, watch = -1, generation, cached_page = -1;
static unsigned cached_count;
static bool cached_more;
static unsigned count, selected, scroll, anchor;
static unsigned page;
static bool more;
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
static char opener[PATH_CAP];
typedef struct {
    char path[PATH_CAP];
    char filter[CIEL_NAME_MAX];
    char title[32];
    bool recursive;
    unsigned selected, scroll, page;
} explorer_tab_t;
static explorer_tab_t tabs[MAX_TABS];
static int tab_count = 1, active_tab = 0;
static void refresh(void);
static void join_path(const char *name, char path[PATH_CAP]);
static void set_notice(const char *text);
static void begin_prompt(int next_mode, const char *initial);

static const char *tab_base_name(const char *path)
{
    if (!path || !*path || (path[0] == '/' && !path[1]))
        return "/";
    const char *p = path;
    for (const char *s = path; *s; s++)
        if (*s == '/' && s[1])
            p = s + 1;
    return p;
}

static void sync_tabs_ui(void)
{
    ciel_strlcpy(tabs[active_tab].path, cwd, sizeof(tabs[active_tab].path));
    ciel_strlcpy(tabs[active_tab].filter, filter, sizeof(tabs[active_tab].filter));
    tabs[active_tab].recursive = browser.recursive;
    tabs[active_tab].selected = selected;
    tabs[active_tab].scroll = scroll;
    tabs[active_tab].page = page;
    ciel_strlcpy(tabs[active_tab].title, tab_base_name(cwd), sizeof(tabs[active_tab].title));
    browser.tab_count = tab_count;
    browser.active_tab = active_tab;
    for (int i = 0; i < tab_count; i++)
        browser.tab_titles[i] = tabs[i].title;
}

static void switch_tab(int idx)
{
    if (idx < 0 || idx >= tab_count || idx == active_tab)
        return;
    sync_tabs_ui();
    active_tab = idx;
    ciel_strlcpy(cwd, tabs[active_tab].path, sizeof(cwd));
    ciel_strlcpy(filter, tabs[active_tab].filter, sizeof(filter));
    browser.recursive = tabs[active_tab].recursive;
    selected = tabs[active_tab].selected;
    scroll = tabs[active_tab].scroll;
    page = tabs[active_tab].page;
    browser.marked = 0;
    sync_tabs_ui();
    refresh();
}

static void open_new_tab(void)
{
    if (tab_count >= MAX_TABS) {
        set_notice("Maximum 4 tabs open");
        return;
    }
    sync_tabs_ui();
    int idx = tab_count++;
    tabs[idx] = tabs[active_tab];
    tabs[idx].filter[0] = 0;
    tabs[idx].recursive = false;
    tabs[idx].selected = tabs[idx].scroll = tabs[idx].page = 0;
    active_tab = idx;
    filter[0] = 0;
    browser.recursive = false;
    selected = scroll = page = 0;
    browser.marked = 0;
    sync_tabs_ui();
    refresh();
}

static void close_tab_at(int idx)
{
    if (tab_count <= 1) {
        closing = true;
        return;
    }
    if (idx < 0 || idx >= tab_count)
        return;
    sync_tabs_ui();
    for (int i = idx; i + 1 < tab_count; i++)
        tabs[i] = tabs[i + 1];
    tab_count--;
    if (active_tab >= tab_count)
        active_tab = tab_count - 1;
    ciel_strlcpy(cwd, tabs[active_tab].path, sizeof(cwd));
    ciel_strlcpy(filter, tabs[active_tab].filter, sizeof(filter));
    browser.recursive = tabs[active_tab].recursive;
    selected = tabs[active_tab].selected;
    scroll = tabs[active_tab].scroll;
    page = tabs[active_tab].page;
    browser.marked = 0;
    sync_tabs_ui();
    refresh();
}

static bool probe_file_meta(const char *path, uint64_t size, char out[96])
{
    out[0] = '\0';
    int fd = ciel_open(path);
    if (fd < 0)
        return false;
    unsigned char hdr[64];
    int n = ciel_read(fd, hdr, sizeof(hdr));
    if (n >= 24 && hdr[0] == 0x89 && hdr[1] == 'P' && hdr[2] == 'N' && hdr[3] == 'G') {
        uint32_t w = ((uint32_t)hdr[16] << 24) | ((uint32_t)hdr[17] << 16) |
                     ((uint32_t)hdr[18] << 8) | hdr[19];
        uint32_t h = ((uint32_t)hdr[20] << 24) | ((uint32_t)hdr[21] << 16) |
                     ((uint32_t)hdr[22] << 8) | hdr[23];
        char a[12], b[12];
        ciel_u32(a, w); ciel_u32(b, h);
        size_t o = ciel_strlcpy(out, "Dimensions: ", 96);
        o += ciel_strlcpy(out + o, a, 96 - o);
        o += ciel_strlcpy(out + o, " x ", 96 - o);
        o += ciel_strlcpy(out + o, b, 96 - o);
        ciel_strlcpy(out + o, " px (PNG)", 96 - o);
        ciel_close(fd);
        return true;
    }
    if (n >= 26 && hdr[0] == 'B' && hdr[1] == 'M') {
        int32_t w = (int32_t)((uint32_t)hdr[18] | ((uint32_t)hdr[19] << 8) |
                              ((uint32_t)hdr[20] << 16) | ((uint32_t)hdr[21] << 24));
        int32_t h = (int32_t)((uint32_t)hdr[22] | ((uint32_t)hdr[23] << 8) |
                              ((uint32_t)hdr[24] << 16) | ((uint32_t)hdr[25] << 24));
        if (h < 0) h = -h;
        if (w > 0 && h > 0) {
            char a[12], b[12];
            ciel_u32(a, (uint32_t)w); ciel_u32(b, (uint32_t)h);
            size_t o = ciel_strlcpy(out, "Dimensions: ", 96);
            o += ciel_strlcpy(out + o, a, 96 - o);
            o += ciel_strlcpy(out + o, " x ", 96 - o);
            o += ciel_strlcpy(out + o, b, 96 - o);
            ciel_strlcpy(out + o, " px (BMP)", 96 - o);
            ciel_close(fd);
            return true;
        }
    }
    /* Quick line count for small text files (<= 64 KiB) */
    if (n > 0 && size <= 65536) {
        bool binary = false;
        unsigned lines = 1;
        for (int i = 0; i < n; i++) {
            if (hdr[i] == 0) { binary = true; break; }
            if (hdr[i] == '\n') lines++;
        }
        if (!binary) {
            unsigned char buf[512];
            int got;
            while ((got = ciel_read(fd, buf, sizeof(buf))) > 0) {
                for (int i = 0; i < got; i++) {
                    if (buf[i] == 0) { binary = true; break; }
                    if (buf[i] == '\n') lines++;
                }
                if (binary) break;
            }
            if (!binary) {
                char num[12];
                ciel_u32(num, lines);
                size_t o = ciel_strlcpy(out, "Text lines: ", 96);
                ciel_strlcpy(out + o, num, 96 - o);
                ciel_close(fd);
                return true;
            }
        }
    }
    ciel_close(fd);
    return false;
}

static void show_properties_dialog(void)
{
    if (selected >= count)
        return;
    const entry_t *e = entries + selected;
    char path[PATH_CAP], size_str[24] = "-", date[12] = "-", extra[96];
    join_path(e->file.name, path);
    if (e->file.type == CIEL_DIRENT_FILE)
        file_size(size_str, e->file.size);
    if (e->date) {
        char digits[12];
        ciel_u32(digits, e->date);
        memcpy(date, digits, 4);
        date[4] = date[7] = '-';
        memcpy(date + 5, digits + 4, 2);
        memcpy(date + 8, digits + 6, 3);
        date[10] = '\0';
    }
    char body[512];
    size_t o = 0;
    o += ciel_strlcpy(body + o, "Name: ", sizeof(body) - o);
    o += ciel_strlcpy(body + o, display_name(e), sizeof(body) - o);
    o += ciel_strlcpy(body + o, "\nLocation: ", sizeof(body) - o);
    o += ciel_strlcpy(body + o, cwd, sizeof(body) - o);
    o += ciel_strlcpy(body + o, "\nType: ", sizeof(body) - o);
    o += ciel_strlcpy(body + o, e->type, sizeof(body) - o);
    if (e->file.type == CIEL_DIRENT_FILE) {
        char exact[16];
        ciel_u32(exact, (uint32_t)e->file.size);
        o += ciel_strlcpy(body + o, "\nSize: ", sizeof(body) - o);
        o += ciel_strlcpy(body + o, size_str, sizeof(body) - o);
        o += ciel_strlcpy(body + o, " (", sizeof(body) - o);
        o += ciel_strlcpy(body + o, exact, sizeof(body) - o);
        o += ciel_strlcpy(body + o, " bytes)", sizeof(body) - o);
    }
    o += ciel_strlcpy(body + o, "\nModified: ", sizeof(body) - o);
    o += ciel_strlcpy(body + o, date, sizeof(body) - o);
    if (e->link) {
        char target[PATH_CAP];
        if (ciel_readlink(path, target, sizeof(target)) < 0)
            ciel_strlcpy(target, "Unavailable", sizeof(target));
        o += ciel_strlcpy(body + o, "\nTarget: ", sizeof(body) - o);
        o += ciel_strlcpy(body + o, target, sizeof(body) - o);
    } else {
        ciel_handler_t handler;
        int r = ciel_handler(CIEL_DOCUMENT, path, CIEL_DEFAULT_HANDLER, &handler);
        o += ciel_strlcpy(body + o, "\nOpens with: ", sizeof(body) - o);
        o += ciel_strlcpy(body + o, r == 1 ? handler.app.name : "Not set", sizeof(body) - o);
    }
    if (e->file.type == CIEL_DIRENT_FILE && probe_file_meta(path, e->file.size, extra)) {
        o += ciel_strlcpy(body + o, "\n", sizeof(body) - o);
        ciel_strlcpy(body + o, extra, sizeof(body) - o);
    }
    ciel_msgbox("Properties", body, CIEL_MB_OK, CIEL_MB_ICON_INFO);
}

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
    if (entry->file.type != CIEL_DIRENT_DIR || (!entry->link && !has_suffix(entry->file.name, ".app")))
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
    selected = scroll = 0;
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
    if (desktop_name)
        return !strcmp(name, desktop_name);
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
    if (browser.sort < 0 && (a->file.type == CIEL_DIRENT_DIR) != (b->file.type == CIEL_DIRENT_DIR))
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
    browser.marked = 0;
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
        if (entry.file.type == CIEL_DIRENT_SYMLINK) {
            char path[PATH_CAP];
            ciel_dirent_t link = entry.file;
            join_path(link.name, path);
            entry.link = true;
            entry.broken = ciel_stat(path, &entry.file) != 1;
            if (entry.broken) {
                entry.file = link;
                entry.icon = "warning";
            } else {
                describe_entry(&entry);
                ciel_strlcpy(entry.file.name, link.name, sizeof(entry.file.name));
            }
        } else
            describe_entry(&entry);
        /* Resolve manifests once per listing, never per 64x64 paint tile. */
        ciel_app_info_t app;
        if (bundle_info(&entry, &app)) {
            if (!entry.link)
                ciel_strlcpy(entry.app_name, app.name, sizeof(entry.app_name));
            ciel_strlcpy(entry.app_icon, app.icon, sizeof(entry.app_icon));
            entry.type = "Application";
        }
        if (entry.link)
            entry.type = entry.broken ? "Broken link" : "Symbolic link";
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

static void search_walk(const char *dir_path, const char *rel_prefix, int depth)
{
    if (depth > 4 || count >= MAX_ENTRIES)
        return;
    int fd = ciel_opendir(dir_path);
    if (fd < 0)
        return;
    while (count < MAX_ENTRIES) {
        entry_t entry = {0};
        if (ciel_readdir_dated(fd, &entry.file, &entry.date) != 1)
            break;
        if (!show_hidden && entry.file.name[0] == '.')
            continue;
        char rel[CIEL_NAME_MAX];
        if (*rel_prefix) {
            size_t pl = strlen(rel_prefix);
            if (pl + 1 + strlen(entry.file.name) >= sizeof(rel))
                continue;
            memcpy(rel, rel_prefix, pl);
            rel[pl] = '/';
            ciel_strlcpy(rel + pl + 1, entry.file.name, sizeof(rel) - pl - 1);
        } else {
            ciel_strlcpy(rel, entry.file.name, sizeof(rel));
        }
        bool is_dir = entry.file.type == CIEL_DIRENT_DIR;
        if (matches(entry.file.name)) {
            describe_entry(&entry);
            ciel_strlcpy(entry.file.name, rel, sizeof(entry.file.name));
            entries[count++] = entry;
            if (count >= MAX_ENTRIES) {
                more = true;
                break;
            }
        }
        if (is_dir && depth < 4) {
            char sub[PATH_CAP];
            if (ciel_path_join(dir_path, entry.file.name, sub, sizeof(sub)) == 0)
                search_walk(sub, rel, depth + 1);
        }
    }
    ciel_close(fd);
}

static void refresh(void)
{
    if (desktop_name)
        return;
    picture[0] = 0;
    close_directory();
    cached_page = -1;
    sync_tabs_ui();
    if (browser.recursive && *filter) {
        count = 0;
        more = false;
        search_walk(cwd, "", 0);
        if (selected >= count)
            selected = count ? count - 1 : 0;
        sort_page();
        ui.dirty = true;
        return;
    }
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
        /* Extensionless text belongs in the editor, not a preview pane. */
        unsigned char data[512];
        int fd = ciel_open(path);
        int n = fd < 0 ? -1 : ciel_read(fd, data, sizeof(data));
        if (fd >= 0)
            ciel_close(fd);
        for (int i = 0; i < n; i++)
            if (data[i] < 32 && data[i] != '\t' && data[i] != '\r' && data[i] != '\n')
                n = -1;
        if (n < 0)
            choose_document(path);
        else {
            result = ciel_launch_default("text_editor", path);
            if (result < 0)
                set_notice(ciel_launch_message(result));
        }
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
    if (entries[selected].broken) {
        set_notice("Cannot resolve link target");
        return;
    }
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
    if (mode == MODE_DELETE || mode == MODE_RENAME || (mode == MODE_BROWSE && ui.popup.count) ||
        mode == MODE_CHOOSER || mode == MODE_PROPERTIES) {
        ui.popup.count = 0;
        mode = MODE_BROWSE;
        set_notice("Folder changed. Select the item again.");
    }
    if (selected < scroll)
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
    browser.places[i] = (ciel_tree_item_t){label, icon, depth, current, divider};
}

static void ensure_trash_path(void)
{
    if (!trash_dir[0] && home[0])
        ciel_path_join(home, ".trash", trash_dir, sizeof(trash_dir));
}

static bool in_trash(void)
{
    ensure_trash_path();
    return trash_dir[0] && !strcmp(cwd, trash_dir);
}

static void trash_meta_path(const char *name, char out[PATH_CAP])
{
    ensure_trash_path();
    char meta[CIEL_NAME_MAX];
    meta[0] = '.';
    ciel_strlcpy(meta + 1, name, sizeof(meta) - 6);
    ciel_strlcpy(meta + strlen(meta), ".orig", sizeof(meta) - strlen(meta));
    ciel_path_join(trash_dir, meta, out, PATH_CAP);
}

static void move_selection_to_trash(void)
{
    if (selected >= count)
        return;
    ensure_trash_path();
    if (!trash_dir[0])
        return;
    ciel_mkdir(trash_dir);
    uint64_t mask = browser.marked ? browser.marked : (1ull << selected);
    unsigned moved = 0;
    for (unsigned i = 0; i < count; i++) {
        if (!(mask & (1ull << i)))
            continue;
        const char *name = entries[i].file.name;
        char src[PATH_CAP], dst[PATH_CAP];
        join_path(name, src);
        char dest_name[CIEL_NAME_MAX];
        ciel_strlcpy(dest_name, name, sizeof(dest_name));
        ciel_path_join(trash_dir, dest_name, dst, sizeof(dst));
        ciel_dirent_t exists;
        for (unsigned n = 2; n < 100 && ciel_stat(dst, &exists) == 1; n++) {
            char suffix[16];
            suffix[0] = '_';
            ciel_u32(suffix + 1, n);
            ciel_strlcpy(dest_name, name, sizeof(dest_name) - strlen(suffix));
            ciel_strlcpy(dest_name + strlen(dest_name), suffix, sizeof(dest_name) - strlen(dest_name));
            ciel_path_join(trash_dir, dest_name, dst, sizeof(dst));
        }
        if (ciel_rename(src, dst) == 0) {
            char meta[PATH_CAP];
            trash_meta_path(dest_name, meta);
            ciel_replace_file(meta, -1, cwd, strlen(cwd));
            moved++;
        }
    }
    if (moved) {
        browser.marked = 0;
        refresh();
        set_notice("Moved to Trash");
    } else if (!(browser.marked & (browser.marked - 1))) {
        begin_prompt(MODE_DELETE, entries[selected].file.name);
    } else {
        set_notice("Could not move items to Trash");
    }
}

static void restore_selection(void)
{
    if (!in_trash() || selected >= count)
        return;
    uint64_t mask = browser.marked ? browser.marked : (1ull << selected);
    unsigned restored = 0;
    for (unsigned i = 0; i < count; i++) {
        if (!(mask & (1ull << i)))
            continue;
        const char *name = entries[i].file.name;
        char src[PATH_CAP], meta[PATH_CAP], orig_dir[PATH_CAP], dst[PATH_CAP];
        join_path(name, src);
        trash_meta_path(name, meta);
        orig_dir[0] = '\0';
        int fd = ciel_open(meta);
        if (fd >= 0) {
            int r = ciel_read(fd, orig_dir, sizeof(orig_dir) - 1);
            ciel_close(fd);
            if (r > 0) {
                orig_dir[r] = '\0';
                while (r > 0 && (orig_dir[r - 1] == '\n' || orig_dir[r - 1] == '\r'))
                    orig_dir[--r] = '\0';
            }
        }
        if (!orig_dir[0])
            ciel_strlcpy(orig_dir, home, sizeof(orig_dir));
        ciel_path_join(orig_dir, name, dst, sizeof(dst));
        if (ciel_rename(src, dst) == 0) {
            ciel_unlink(meta);
            restored++;
        }
    }
    if (restored) {
        browser.marked = 0;
        refresh();
        set_notice("Restored from Trash");
    } else {
        set_notice("Could not restore item");
    }
}

static void empty_trash(void)
{
    ensure_trash_path();
    if (!trash_dir[0])
        return;
    int d = ciel_open(trash_dir);
    if (d < 0)
        return;
    char names[64][CIEL_NAME_MAX];
    unsigned n = 0;
    ciel_dirent_t ent;
    while (n < 64 && ciel_readdir(d, &ent) == 1) {
        if (strcmp(ent.name, ".") && strcmp(ent.name, ".."))
            ciel_strlcpy(names[n++], ent.name, sizeof(names[0]));
    }
    ciel_close(d);
    for (unsigned i = 0; i < n; i++) {
        char p[PATH_CAP];
        if (!ciel_path_join(trash_dir, names[i], p, sizeof(p)))
            ciel_unlink(p);
    }
    if (in_trash())
        refresh();
    set_notice("Trash emptied");
}

static void build_sidebar(void)
{
    ensure_trash_path();
    browser.place_count = 0;
    if (!browser.tree) {
        place("Home", "home", home, "", 0, 0, false);
        for (unsigned i = 0; i < home_count; i++)
            place(home_dirs[i].name, "folder", home, home_dirs[i].name, 0, 0, false);
        if (trash_dir[0])
            place("Trash", "delete", home, ".trash", 0, 0, false);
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

static bool place_path(int i, char path[PATH_CAP])
{
    unsigned length = destinations[i].prefix;
    if (length)
        ciel_strlcpy(path, cwd, length + 1);
    else if (ciel_path_join(destinations[i].base, destinations[i].name, path, PATH_CAP))
        return false;
    return true;
}

static void open_place(int i)
{
    char path[PATH_CAP];
    if (place_path(i, path)) {
        if (trash_dir[0] && !strcmp(path, trash_dir))
            ciel_mkdir(trash_dir);
        navigate(path, true);
    }
}

static void update_menus(void)
{
    bool nothing = selected >= count;
    bool no_file = nothing || entries[selected].file.type != CIEL_DIRENT_FILE;
    file_items[2].disabled = file_items[6].disabled = file_items[7].disabled = nothing;
    file_items[3].disabled = edit_items[3].disabled = no_file;
    file_items[8].disabled = nothing;
    file_items[9].disabled = nothing || (browser.marked & (browser.marked - 1));
    edit_items[0].disabled = edit_items[1].disabled = nothing;
    view_items[0].checked = !browser.simple && !browser.icons;
    view_items[1].checked = browser.icons;
    view_items[2].checked = browser.simple && !browser.icons;
    view_items[3].checked = !browser.tree;
    view_items[4].checked = browser.tree;
    view_items[5].checked = show_hidden;
    go_items[0].disabled = !history_at;
    go_items[1].disabled = history_at + 1 >= history_count;
}

static int flush(void)
{
    if (ui.dirty) {
        browser.path = mode == MODE_LOCATION ? form : cwd;
        browser.editing = mode == MODE_LOCATION;
        browser.filter = filter;
        browser.entries = entries;
        browser.count = count;
        browser.selected = selected;
        browser.page = page;
        browser.more = more;
        unsigned rows = visible_rows();
        if (selected < scroll)
            scroll = selected;
        if (selected >= scroll + rows)
            scroll = selected - rows + 1;
        if (scroll + rows > browser.count)
            scroll = browser.count > rows ? browser.count - rows : 0;
        browser.scroll = scroll;
        update_menus();
        build_sidebar();
        if (browser.place_scroll >= browser.place_count)
            browser.place_scroll = 0;
        char path[PATH_CAP] = "";
        bool audio = selected < count && !strcmp(entries[selected].icon, "audio_file");
        if (!browser.tree && selected < count && sidebar_width(&browser, ui.width) &&
            (audio || !strcmp(entries[selected].icon, "image_file")))
            join_path(entries[selected].file.name, path);
        if (strcmp(path, picture) || (!path[0] && (browser.pixels || browser.audio[0]))) {
            ciel_strlcpy(picture, path, sizeof(picture));
            browser.audio[0] = 0;
            thumbnail(&browser, path[0] && !audio ? path : NULL,
                      (path[0] && !audio) || cached ? sizeof(first_page) : 0);
            if (audio && path[0])
                audio_summary(&browser, path);
        }
    }
    return ciel_widget_flush(&ui);
}

static int history_rows(void)
{
    int rows = ((int)ui.height - BAR - TOOLBAR - STATUS_H) / ROW_H;
    return (int)history_count < rows ? (int)history_count : rows;
}

static ciel_dialog_t prompt(void)
{
    if (desktop_name)
        return (ciel_dialog_t){{0, 0, ui.width, ui.height}, NULL,
                               mode == MODE_DELETE ? "Delete" :
                               mode == MODE_PROPERTIES || mode == MODE_BROWSE ? NULL : "OK",
                               mode == MODE_PROPERTIES || mode == MODE_BROWSE ? "Close" : "Cancel"};
    const char *title = mode == MODE_DELETE ? "Delete item?" : mode == MODE_PROPERTIES ?
        "Properties" : mode == MODE_RENAME ? "Rename" : mode == MODE_NEW_DIR ?
        "New folder" : mode == MODE_NEW_FILE ? "New file" : mode == MODE_SEARCH ?
        "Search subfolders" : "Filter folder";
    int width = ui.width < 412 ? (int)ui.width - 12 : 400;
    int height = mode == MODE_PROPERTIES ? 206 : 124;
    return (ciel_dialog_t){{((int)ui.width - width) / 2,
                            ((int)ui.height + BAR - height) / 2, width, height},
                           title, mode == MODE_DELETE ? "Delete" : mode == MODE_PROPERTIES ?
                           NULL : "OK", mode == MODE_PROPERTIES ? "Close" : "Cancel"};
}

static ciel_box_t field(void)
{
    ciel_box_t b = prompt().box;
    return mode == MODE_LOCATION ? address_box(ui.width) :
           (ciel_box_t){b.x + 12, b.y + 40, b.width - 24, 27};
}

static void properties(ciel_canvas_t *c, ciel_box_t b)
{
    if (selected >= count)
        return;
    const entry_t *e = entries + selected;
    char size[24] = "-", date[11] = "-";
    if (e->file.type == CIEL_DIRENT_FILE)
        file_size(size, e->file.size);
    if (e->date) {
        char digits[11];
        ciel_u32(digits, e->date);
        memcpy(date, digits, 4);
        date[4] = date[7] = '-';
        memcpy(date + 5, digits + 4, 2);
        memcpy(date + 8, digits + 6, 3);
    }
    const char *labels[] = {"Name", "Folder", "Type", "Size", "Modified", e->link ? "Target" : "Opens with"};
    const char *values[] = {e->file.name, cwd, e->type, size, date, opener};
    for (int i = 0; i < 6; i++) {
        int y = b.y + 33 + i * 21;
        ciel_canvas_text(c, b.x + 12, y, 88, labels[i], c->theme->muted);
        ciel_canvas_text(c, b.x + 108, y, b.width - 120, values[i], c->theme->foreground);
    }
}

static bool executable(const char *name)
{
    char path[PATH_CAP], resolved[PATH_CAP];
    ciel_runner_t runner;
    join_path(name, path);
    return has_suffix(name, ".elf") || ciel_runner_find(path, &runner) ||
           (!ciel_command_resolve(path, resolved, sizeof(resolved)) && !strcmp(path, resolved));
}

static void context_menu(int x, int y, bool item)
{
    bool file = item && entries[selected].file.type == CIEL_DIRENT_FILE;
    static ciel_popup_item_t items[CIEL_FILE_MENU_MAX + 4];
    unsigned n = 0;
    if (item) {
        char desktop[PATH_CAP];
        bool on_desktop = !ciel_path(CIEL_PATH_DESKTOP, NULL, desktop, sizeof(desktop)) &&
                          !strcmp(cwd, desktop);
        ciel_file_command_t commands[CIEL_FILE_MENU_MAX];
        n = ciel_file_menu(commands, file, file && executable(entries[selected].file.name),
                           !!(browser.marked & (browser.marked-1)), on_desktop);
        for (unsigned i = 0; i < n; i++)
            items[i] = (ciel_popup_item_t){commands[i].label, commands[i].icon, commands[i].action};
        if (in_trash())
            items[n++] = (ciel_popup_item_t){"Restore", "undo", ACTION_RESTORE};
        else if (!file)
            items[n++] = (ciel_popup_item_t){"Open Terminal here", "terminal", ACTION_TERMINAL};
    } else {
        if (in_trash()) {
            items[n++] = (ciel_popup_item_t){"Empty Trash", "delete", ACTION_EMPTY_TRASH};
            items[n++] = (ciel_popup_item_t){"Refresh       F5", "refresh", ACTION_REFRESH};
        } else {
            items[n++] = (ciel_popup_item_t){"New folder", "new_folder", ACTION_NEW_DIR};
            items[n++] = (ciel_popup_item_t){"New file", "new", ACTION_NEW_FILE};
            items[n++] = (ciel_popup_item_t){"Open Terminal here", "terminal", ACTION_TERMINAL};
            items[n++] = (ciel_popup_item_t){"Paste     Ctrl+V", "paste", ACTION_PASTE};
            items[n++] = (ciel_popup_item_t){"Refresh       F5", "refresh", ACTION_REFRESH};
        }
    }
    ciel_widget_popup(&ui, x, y, items, n);
    dragging = 0;
    last_click = MAX_ENTRIES;
}

static void paint(ciel_widget_view_t *view, ciel_canvas_t *canvas, void *context)
{
    (void)context;
    const ciel_gui_theme_t *theme = &view->theme;
    int w = view->width, h = view->height;
    if (!desktop_name)
        paint_browser(canvas, &browser);
    if (desktop_name && mode == MODE_BROWSE) {
        ciel_canvas_dialog(canvas, prompt());
        ciel_canvas_icon(canvas, "warning", 14, 15, 24);
        ciel_canvas_text(canvas, 48, 20, w-58, notice, theme->danger);
        return;
    }
    if (!desktop_name && notice[0])
        ciel_canvas_gradient(canvas, 0, h - STATUS_H + 2, w, STATUS_H - 2, theme->background, theme->panel);
    if (mode == MODE_CHOOSER) {
        ciel_chooser_paint(&chooser, view, canvas);
    } else if (mode == MODE_HISTORY) {
        int width = address_end(w) - ADDRESS_X;
        int top = BAR + TOOLBAR - 7, n = history_rows();
        ciel_canvas_fill(canvas, ADDRESS_X, top, width, n * ROW_H + 2, theme->surface);
        ciel_canvas_frame(canvas, ADDRESS_X, top, width, n * ROW_H + 2, theme->border);
        for (int i = 0; i < n; i++) {
            unsigned index = history_count - 1 - i;
            int y = top + 1 + i * ROW_H;
            if (index == history_pick)
                ciel_canvas_fill(canvas, ADDRESS_X + 1, y, width - 2, ROW_H, theme->selection);
            ciel_canvas_text(canvas, ADDRESS_X + 6, y + 3, width - 12, history[index],
                             index == history_pick ? theme->accent_text : theme->foreground);
        }
    } else if (mode != MODE_BROWSE && mode != MODE_LOCATION) {
        ciel_dialog_t d = prompt();
        ciel_canvas_dialog(canvas, d);
        if (desktop_name) {
            const char *label = mode == MODE_DELETE ? "Permanently delete this item?" :
                                mode == MODE_PROPERTIES ? "On the desktop" :
                                mode == MODE_RENAME ? "New name:" : "Name:";
            ciel_canvas_text(canvas, 12, 11, w-24, label, theme->foreground);
            if (*notice)
                ciel_canvas_text(canvas, 12, 73, w-24, notice, theme->danger);
        }
        if (mode == MODE_PROPERTIES)
            properties(canvas, d.box);
        else if (mode == MODE_DELETE)
            ciel_canvas_text(canvas, d.box.x + 14, d.box.y + 44, d.box.width - 28,
                             form, theme->danger);
        else
            ciel_canvas_input(canvas, field(), form, &browser.edit, true);
    } else if (notice[0]) {
        ciel_canvas_text(canvas, 8, h - STATUS_H + 4, w - 16, notice, theme->accent);
    }
}

static void begin_prompt(int next_mode, const char *initial)
{
    mode = next_mode;
    ciel_strlcpy(form, initial ? initial : "", sizeof(form));
    ciel_input_begin(&browser.edit, form, true);
    if (mode == MODE_RENAME && selected < count && entries[selected].file.type == CIEL_DIRENT_FILE)
        for (unsigned i = 1; form[i]; i++)
            if (form[i] == '.')
                browser.edit.caret = i;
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
    if (action == MODE_FILTER || action == MODE_SEARCH) {
        if (strlen(form) >= sizeof(filter)) {
            set_notice("Search query is too long");
            return;
        }
        ciel_strlcpy(filter, form, sizeof(filter));
        browser.recursive = (action == MODE_SEARCH) && (*filter != '\0');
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
            uint64_t mask = browser.marked ? browser.marked : (1ull << selected);
            int err = 0;
            unsigned deleted = 0;
            for (unsigned i = 0; i < count; i++) {
                if (!(mask & (1ull << i)))
                    continue;
                join_path(entries[i].file.name, path);
                int r = ciel_unlink(path);
                if (r < 0)
                    err = r;
                else {
                    if (in_trash()) {
                        char meta[PATH_CAP];
                        trash_meta_path(entries[i].file.name, meta);
                        ciel_unlink(meta);
                    }
                    deleted++;
                }
            }
            if (deleted) {
                browser.marked = 0;
                refresh();
                if (!desktop_name)
                    set_notice(err ? ciel_strerror(err) : "Deleted");
            } else if (err) {
                set_notice(ciel_strerror(err));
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
        if (!desktop_name)
            set_notice("Done");
    } else {
        set_notice(ciel_strerror(result));
    }
}

static unsigned selection_paths(char *paths, unsigned capacity)
{
    if (selected >= count)
        return 0;
    unsigned used = 0;
    uint64_t mask = browser.marked ? browser.marked : 1ull << selected;
    for (unsigned i = 0; i < count; i++) {
        if (!(mask & (1ull << i)))
            continue;
        if (ciel_path_join(cwd, entries[i].file.name, paths + used, capacity - used)) {
            set_notice("Selection too large");
            return 0;
        }
        used += strlen(paths + used) + 1;
    }
    return used;
}

static void copy_selection(bool move)
{
    char paths[CIEL_CLIPBOARD_MAX];
    unsigned used = selection_paths(paths, sizeof(paths));
    if (!used)
        return;
    if (ciel_clipboard_set(paths, used,
            move ? CIEL_CLIPBOARD_FILE_MOVE :
                   CIEL_CLIPBOARD_FILE_COPY) == 0)
        set_notice(desktop_name ? "" : move ? "Cut: choose destination and paste" :
                          "Copied: choose destination and paste");
    else
        set_notice("Clipboard unavailable");
}

static int paste_item(const char *source, const char *folder, bool move)
{
    const char *name = source;
    for (const char *at = source; *at; at++)
        if (*at == '/')
            name = at + 1;
    char target[PATH_CAP];
    if (!*name || !strcmp(name, ".") || !strcmp(name, ".."))
        return CIEL_ERR_INVALID;
    if (ciel_path_join(folder, name, target, sizeof(target)))
        return CIEL_ERR_INVALID;
    if (move)
        return ciel_rename(source, target);
    int result = ciel_copy(source, target);
    if (result != CIEL_ERR_EXISTS)
        return result;
    /* Retry collisions with an unused sibling. Keep the original suffix
     * so that a copy still opens with the same application. */
    ciel_dirent_t info;
    if (ciel_stat(source, &info) != 1) {
        char link[PATH_CAP];
        if (ciel_readlink(source, link, sizeof(link)) < 0)
            return CIEL_ERR_NOT_FOUND;
        info.type = CIEL_DIRENT_SYMLINK;
    }
    const char *dot = name + strlen(name);
    if (info.type == CIEL_DIRENT_FILE)
        for (const char *p = name + 1; *p; p++)
            if (*p == '.')
                dot = p;
    for (unsigned i = 1; result == CIEL_ERR_EXISTS && i <= 99; i++) {
        char suffix[16] = " - Copy", copy[CIEL_NAME_MAX];
        if (i > 1) {
            char number[11];
            ciel_u32(number, i);
            suffix[7] = ' ';
            ciel_strlcpy(suffix + 8, number, sizeof(suffix) - 8);
        }
        size_t stem = dot - name;
        if (strlen(dot) + strlen(suffix) + 1 >= sizeof(copy))
            return CIEL_ERR_EXISTS;
        if (stem + strlen(dot) + strlen(suffix) >= sizeof(copy))
            stem = sizeof(copy) - strlen(dot) - strlen(suffix) - 1;
        memcpy(copy, name, stem);
        ciel_strlcpy(copy + stem, suffix, sizeof(copy) - stem);
        ciel_strlcpy(copy + strlen(copy), dot, sizeof(copy) - strlen(copy));
        if (ciel_path_join(folder, copy, target, sizeof(target)))
            return CIEL_ERR_NAME_TOO_LONG;
        result = ciel_copy(source, target);
    }
    return result;
}

static void paste(void)
{
    char paths[CIEL_CLIPBOARD_MAX];
    unsigned kind;
    int size = ciel_clipboard_get(paths, sizeof(paths), &kind);
    if (size < 2 || paths[size - 1] ||
        (kind != CIEL_CLIPBOARD_FILE_COPY && kind != CIEL_CLIPBOARD_FILE_MOVE)) {
        set_notice("No file in clipboard");
        return;
    }
    bool move = kind == CIEL_CLIPBOARD_FILE_MOVE;
    int at = 0, result = 0;
    while (at < size) {
        const char *path = paths + at;
        result = *path == '/' && strlen(path) < PATH_CAP ? paste_item(path, cwd, move) : CIEL_ERR_INVALID;
        if (result)
            break;
        at += strlen(path) + 1;
    }
    if (at) {
        if (move)
            ciel_clipboard_set(at < size ? paths + at : "", at < size ? size - at : 1, kind);
        refresh();
    }
    set_notice(result ? ciel_strerror(result) : desktop_name ? "" : move ? "Moved" : "Copied");
}

static bool drop_folder(const ciel_gui_event_t *e, char folder[PATH_CAP])
{
    if (e->y < LIST_Y || e->y >= (int)ui.height - STATUS_H || e->x >= (int)ui.width - TRACK)
        return false;
    if (e->x < sidebar_width(&browser, ui.width)) {
        int i = ciel_tree_at(sidebar_tree(&browser, ui.width, ui.height), e->x, e->y);
        return i >= 0 && place_path(i, folder);
    }
    unsigned row = scroll + (e->y - LIST_Y) / ROW_H;
    if (row < count && entries[row].file.type == CIEL_DIRENT_DIR)
        return !ciel_path_join(cwd, entries[row].file.name, folder, PATH_CAP);
    ciel_strlcpy(folder, cwd, PATH_CAP);
    return true;
}

static void receive_drop(const ciel_gui_event_t *e)
{
    char folder[PATH_CAP];
    if (mode != MODE_BROWSE || ui.menu.open >= 0 || ui.popup.count ||
        (e->type == CIEL_GUI_DROP && !drop_folder(e, folder))) {
        ciel_gui_drag_cancel(ui.handle, e->code);
        return;
    }
    if (e->ch == CIEL_DROP_EXPORT) {
        if (ciel_gui_drop_folder(ui.handle, e->code, folder))
            set_notice("Drop cancelled");
        return;
    }
    char paths[CIEL_DROP_MAX + PATH_CAP];
    int bytes = ciel_gui_drop_read(ui.handle, e->code, paths, sizeof(paths));
    if (bytes <= 0)
        return;
    int at = 0;
    if (e->type == CIEL_GUI_DRAG_SAVE) {
        ciel_strlcpy(folder, paths, sizeof(folder));
        at = strlen(paths) + 1;
    }
    ciel_dirent_t dir;
    if (ciel_stat(folder, &dir) != 1 || dir.type != CIEL_DIRENT_DIR) {
        set_notice("Destination unavailable");
        return;
    }
    int rc = 0;
    while (at < bytes && !rc) {
        rc = paste_item(paths + at, folder, false);
        at += strlen(paths + at) + 1;
    }
    refresh();
    set_notice(rc ? ciel_strerror(rc) : "Copied");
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
    case ACTION_HELP:
        ciel_msgbox("File Explorer - Keyboard Help",
                    "Ctrl+L: Go to location\n"
                    "Ctrl+F: Filter folder (Esc clears)\n"
                    "Ctrl+H: Show hidden files\n"
                    "Ctrl+O: Open with...\n"
                    "Ctrl+N: New folder    Ctrl+T: New file\n"
                    "Ctrl+Enter: Browse an app bundle\n"
                    "F2: Rename    F5: Refresh",
                    CIEL_MB_OK, CIEL_MB_ICON_INFO);
        return;
    case ACTION_NEW_TAB:
        open_new_tab();
        return;
    case ACTION_CLOSE_TAB:
        close_tab_at(active_tab);
        return;
    case ACTION_DETAILS:
        browser.simple = false;
        browser.icons = false;
        return;
    case ACTION_ICONS:
        browser.icons = true;
        browser.simple = false;
        scroll = 0;
        return;
    case ACTION_LIST:
        browser.simple = true;
        browser.icons = false;
        return;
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
    case ACTION_TERMINAL: {
        int result = ciel_app_launch("org.ciel.terminal", cwd);
        if (result < 0)
            set_notice(ciel_launch_message(result));
        return;
    }
    case ACTION_TRASH:
        ensure_trash_path();
        if (trash_dir[0]) {
            ciel_mkdir(trash_dir);
            navigate(trash_dir, true);
        }
        return;
    case ACTION_RESTORE:
        restore_selection();
        return;
    case ACTION_EMPTY_TRASH:
        if (ciel_msgbox("Empty Trash",
                        "Permanently delete all items in the Trash?\nThis action cannot be undone.",
                        CIEL_MB_ACCEPT | CIEL_MB_CANCEL,
                        CIEL_MB_ICON_WARNING) == CIEL_MB_ACCEPT)
            empty_trash();
        return;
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
        char path[PATH_CAP];
        ciel_strlcpy(path, cwd, sizeof(path));
        parent(path);
        navigate(path, true);
    } else if (id == ACTION_REFRESH) {
        refresh();
    } else if (id == ACTION_PASTE) {
        paste();
    } else if (id == ACTION_FILTER) {
        begin_prompt(MODE_FILTER, filter);
    } else if (id == ACTION_SEARCH) {
        begin_prompt(MODE_SEARCH, filter);
    } else if (id == ACTION_NEW_DIR || id == ACTION_NEW_FILE) {
        begin_prompt(id == ACTION_NEW_DIR ? MODE_NEW_DIR : MODE_NEW_FILE, "");
    } else if (id == ACTION_COPY || id == ACTION_CUT) {
        copy_selection(id == ACTION_CUT);
    } else if (id == ACTION_OPEN) {
        enter_selected();
    } else if (selected < count) {
        char path[PATH_CAP];
        join_path(entries[selected].file.name, path);
        if (id == ACTION_RENAME && (browser.marked & (browser.marked - 1))) {
            set_notice("Select a single item first");
        } else if (id == ACTION_OPEN_WITH) {
            choose_document(path);
        } else if (id == ACTION_SHORTCUT) {
            char link[PATH_CAP];
            if (ciel_path(CIEL_PATH_DESKTOP, display_name(&entries[selected]), link, sizeof(link)))
                set_notice("Invalid desktop link name");
            else {
                int r = ciel_symlink(path, link);
                set_notice(r ? ciel_strerror(r) : "Desktop link created");
            }
        } else if (id == ACTION_PROPERTIES) {
            if (desktop_name) {
                if (entries[selected].link) {
                    if (ciel_readlink(path, opener, sizeof(opener)) < 0)
                        ciel_strlcpy(opener, "Unavailable", sizeof(opener));
                } else {
                    ciel_handler_t handler;
                    int r = ciel_handler(CIEL_DOCUMENT, path, CIEL_DEFAULT_HANDLER, &handler);
                    ciel_strlcpy(opener, r == 1 ? handler.app.name : "Not set", sizeof(opener));
                }
                mode = MODE_PROPERTIES;
            } else {
                show_properties_dialog();
            }
        } else if (id == ACTION_RUN) {
            ciel_runner_t runner;
            const char *args[] = {path};
            int result = ciel_runner_find(path, &runner) ? ciel_app_launch(runner.app, path) :
                         ciel_spawn(path, 1, args);
            if (result < 0)
                set_notice(ciel_launch_message(result));
        } else if (id == ACTION_DELETE) {
            if (!desktop_name && !in_trash())
                move_selection_to_trash();
            else
                begin_prompt(MODE_DELETE,
                             (browser.marked & (browser.marked - 1)) ? "Selected items" :
                             entries[selected].file.name);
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
        int result = choice->kind == CIEL_OTHER_APPS ? ciel_app_launch(choice->app.id, chooser.key) :
                     ciel_open_with(chooser.key, choice->app.id);
        if (result < 0)
            set_notice(ciel_launch_message(result));
        else if (action == CIEL_REMEMBER &&
                 ciel_set_default(choice->kind, choice->key, choice->app.id))
            set_notice("Opened, but could not save the default");
        else
            set_notice(!desktop_name && action == CIEL_REMEMBER ? "Default saved" : "");
        return;
    }
}

static void scroll_list(int amount)
{
    int max = (int)count - (int)visible_rows();
    int next = (int)scroll + amount;
    if (amount > 0 && more && (int)scroll >= max)
        turn_page(true);
    else if (amount < 0 && page && !scroll)
        turn_page(false);
    else {
        if (next > max)
            next = max;
        scroll = next < 0 ? 0 : (unsigned)next;
        if (selected < scroll || selected >= scroll + visible_rows()) {
            selected = scroll;
            browser.marked = 0;
            anchor = selected;
        }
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
        if (x < end - 22) {
            char dest[PATH_CAP];
            if (mode != MODE_LOCATION && breadcrumb_hit(cwd, ui.width, x, dest)) {
                if (strcmp(dest, cwd) != 0)
                    navigate(dest, true);
                else
                    on_action(&ui, ACTION_LOCATION, NULL);
            } else {
                on_action(&ui, ACTION_LOCATION, NULL);
            }
        } else {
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

static void select_to(unsigned index)
{
    if (anchor >= count)
        anchor = selected;
    unsigned lo = anchor < index ? anchor : index, hi = anchor > index ? anchor : index;
    browser.marked = (UINT64_MAX << lo) & (UINT64_MAX >> (63 - hi));
    selected = index;
}

static void mouse(const ciel_gui_event_t *e)
{
    int x = e->x, y = e->y, w = ui.width, h = ui.height;
    if (e->ch) {
        if (x < sidebar_width(&browser, w) && y >= LIST_Y && y < h - STATUS_H) {
            int limit = sidebar_limit(&browser, w, h);
            if ((int32_t)e->ch > 0 && browser.place_scroll)
                browser.place_scroll--;
            else if ((int32_t)e->ch < 0 && browser.place_scroll + 1 < browser.place_count &&
                     ciel_tree_end(sidebar_tree(&browser, w, h)) > limit)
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
        if (left) {
            toolbar_click(x);
            if (mode == MODE_LOCATION)
                ciel_input_event(&browser.edit, field(), form, sizeof(form), e);
        } else if (x >= ADDRESS_X && x < address_end(w) - 22) {
            begin_prompt(MODE_LOCATION, cwd);
            ciel_input_popup(&ui, e, field(), &browser.edit, form, sizeof(form));
        }
        return;
    }
    if (x < sidebar_width(&browser, w)) {
        if (!left)
            return;
        if (y < LIST_Y)
            on_action(&ui, x < sidebar_width(&browser, w) / 2 ? ACTION_PLACES : ACTION_TREE, NULL);
        else {
            int i = ciel_tree_at(sidebar_tree(&browser, w, h), x, y);
            if (i >= 0)
                open_place(i);
        }
        return;
    }
    if (x >= w - TRACK) {
        if (!left)
            return;
        scroll_list(ciel_scrollbar_position(list_scrollbar(&browser, w, h), y) - (int)scroll);
        return;
    }
    int ly = explorer_list_y(&browser);
    if (browser.tab_count > 1 && y >= BAR + TOOLBAR && y < BAR + TOOLBAR + TAB_H) {
        if (!left)
            return;
        bool is_new = false, is_close = false;
        int hit = explorer_tab_hit(&browser, w, x, y, &is_new, &is_close);
        if (is_new)
            open_new_tab();
        else if (hit >= 0) {
            if (is_close)
                close_tab_at(hit);
            else
                switch_tab(hit);
        }
        return;
    }
    if (!browser.icons && y < ly) {
        if (!left || !count)
            return;
        for (int i = 0; i < COL_END; i++) {
            if (x >= column_x(&browser, w, i + 1))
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
    unsigned index = count;
    if (browser.icons) {
        int start = sidebar_width(&browser, w) + 6;
        int cols = explorer_icon_cols(&browser, w);
        int col = (x - start) / ICON_CELL_W;
        int row = (y - ly) / ICON_CELL_H;
        if (x >= start && col >= 0 && col < cols && y >= ly && row >= 0)
            index = (scroll + (unsigned)row) * (unsigned)cols + (unsigned)col;
    } else {
        unsigned row = (y - ly) / ROW_H;
        if (y >= ly && row < visible_rows())
            index = row + scroll;
    }
    if (index >= count) {
        last_click = MAX_ENTRIES;
        if (!left)
            context_menu(x, y, false);
        return;
    }
    notice[0] = 0;
    ui.dirty = true;
    if (!left) {
        if (!(browser.marked & (1ull << index)))
            browser.marked = 0;
        selected = index;
        context_menu(x, y, true);
        return;
    }
    unsigned mods = CIEL_MOUSE_KEYS(e->mods);
    if (mods & (CIEL_MOD_CTRL | CIEL_MOD_SHIFT)) {
        if (mods & CIEL_MOD_SHIFT)
            select_to(index);
        else {
            if (!browser.marked)
                browser.marked = 1ull << selected;
            browser.marked ^= 1ull << index;
            anchor = selected = index;
            if (browser.marked && !(browser.marked & (1ull << index)))
                for (selected = 0; !(browser.marked & (1ull << selected)); selected++)
                    ;
        }
        last_click = MAX_ENTRIES;
        dragging = 0;
        return;
    }
    if (!(browser.marked & (1ull << index)))
        browser.marked = 0;
    selected = anchor = index;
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
        char paths[CIEL_DROP_MAX];
        unsigned size = selection_paths(paths, sizeof(paths));
        if (size)
            ciel_gui_drag_files(ui.handle, paths, size);
    }
}

/* Desktop actions run as the ordinary file manager, not as VFS operations
 * in the compositor. Only the requested prompt gets a window. */
static int desktop_action(const char *arg)
{
    if (!arg[0] || arg[1] != ':' || ciel_path(CIEL_PATH_DESKTOP, NULL, cwd, sizeof(cwd)))
        return 1;
    unsigned id = arg[0];
    desktop_name = arg+2;
    if (id != ACTION_NEW_DIR && id != ACTION_NEW_FILE && id != ACTION_PASTE) {
        watch = ciel_watch(cwd);
        generation = ciel_fs_action(CIEL_FS_GENERATION, NULL, NULL);
        directory = ciel_opendir(cwd);
        read_page(0, false);
        if (!count)
            set_notice("Item is no longer on the desktop.");
        else {
            bool file = entries[0].file.type == CIEL_DIRENT_FILE;
            ciel_file_command_t commands[CIEL_FILE_MENU_MAX];
            unsigned n = ciel_file_menu(commands, file, file && executable(desktop_name), 0, 1);
            unsigned i = 0;
            while (i < n && commands[i].action != id)
                i++;
            if (i == n || (id == ACTION_OPEN && !file))
                return 1;
        }
    }
    if (!*notice)
        on_action(&ui, id, NULL);
    if (mode == MODE_BROWSE && !*notice)
        return 0;

    const char *title = mode == MODE_NEW_FILE ? "New file" : mode == MODE_NEW_DIR ? "New folder" :
                        mode == MODE_RENAME ? "Rename" : mode == MODE_DELETE ? "Delete item?" :
                        mode == MODE_PROPERTIES ? "Properties" : "Desktop";
    int height = mode == MODE_CHOOSER || mode == MODE_PROPERTIES ? 248 : 166;
    if (ciel_widget_open(&ui, title, 408, height) < 0)
        return 1;
    ciel_ioctl(0, CIEL_IOCTL_WINDOW_DIALOG, (uintptr_t)"folder");
    ui.on_paint = paint;
    while (ciel_widget_flush(&ui) == 0) {
        unsigned ready;
        ciel_gui_event_t e;
        int next = ciel_widget_next(&ui, watch, &ready, &e);
        if (next < 0)
            break;
        if (ready || (watch < 0 && count && generation != ciel_fs_action(CIEL_FS_GENERATION, NULL, NULL))) {
            if (watch >= 0)
                ciel_close(watch);
            watch = -1;
            count = 0;
            mode = MODE_BROWSE;
            set_notice("Desktop changed. Select the item again.");
            continue;
        }
        if (!next)
            continue;
        if (e.type == CIEL_GUI_CLOSE)
            break;
        if (mode == MODE_CHOOSER) {
            file_menu(&e);
            if (mode == MODE_BROWSE && !*notice)
                break;
            continue;
        }
        bool edit = mode == MODE_NEW_DIR || mode == MODE_NEW_FILE || mode == MODE_RENAME;
        if (edit && ciel_input_popup(&ui, &e, field(), &browser.edit, form, sizeof(form)))
            continue;
        int choice = edit && e.type == CIEL_GUI_KEY && e.code == CIEL_KEY_ENTER ?
                     CIEL_DIALOG_ACCEPT : ciel_dialog_event(prompt(), &e);
        if (choice == CIEL_DIALOG_CANCEL)
            break;
        if (choice == CIEL_DIALOG_ACCEPT) {
            int previous = mode;
            notice[0] = 0;
            finish_prompt();
            if (!*notice)
                break;
            mode = previous;
        } else if (edit && ciel_input_event(&browser.edit, field(), form, sizeof(form), &e))
            set_notice("");
        else if (e.type == CIEL_GUI_RESIZE)
            ui.dirty = true;
    }
    ciel_widget_close(&ui);
    return 0;
}

int main(int argc, char **argv)
{
    size_t prefix = sizeof(CIEL_DESKTOP_ACTION)-1;
    if (argc == 2 && strlen(argv[1]) >= prefix && !memcmp(argv[1], CIEL_DESKTOP_ACTION, prefix))
        return desktop_action(argv[1]+prefix);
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
    ciel_gui_hover(ui.handle, CIEL_GUI_SURFACE_MAX_HEIGHT);
    ciel_gui_drop_target(ui.handle, CIEL_DROP_FILES | CIEL_DROP_EXPORT);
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
        if (event.type == CIEL_GUI_DROP || event.type == CIEL_GUI_DRAG_SAVE) {
            receive_drop(&event);
            if (flush() < 0)
                break;
            continue;
        }
        if (event.type == CIEL_GUI_BLUR || event.type == CIEL_GUI_KEY) {
            last_click = MAX_ENTRIES;
            dragging = 0;
        }
        if ((mode == MODE_LOCATION || mode == MODE_FILTER || mode == MODE_SEARCH || mode == MODE_RENAME ||
             mode == MODE_NEW_FILE || mode == MODE_NEW_DIR) &&
            ciel_input_popup(&ui, &event, field(), &browser.edit, form, sizeof(form))) {
            if (flush() < 0)
                break;
            continue;
        }
        if (mode == MODE_LOCATION && event.type == CIEL_GUI_MOUSE && event.code &&
            (event.y < BAR || event.y >= BAR + TOOLBAR ||
             event.x < ADDRESS_X || event.x >= address_end(ui.width) - 22)) {
            mode = MODE_BROWSE;
            ui.dirty = true;
        }
        if (event.type == CIEL_GUI_CHILD_EXIT) {
            ciel_wait(event.code, 0);
            if (watch < 0)
                refresh();
        }
        if (mode == MODE_HISTORY) {
            history_event(&event);
            if (flush() < 0)
                break;
            continue;
        }
        if (event.type == CIEL_GUI_HANDLERS_CHANGED && mode == MODE_CHOOSER) {
            mode = MODE_BROWSE;
            set_notice("Applications changed. Choose again.");
        }
        if (mode == MODE_BROWSE && ui.menu.open < 0 && !ui.popup.count &&
            ciel_split_event(&browser.split, browser_split(ui.width, ui.height), &event)) {
            dragging = 0;
            last_click = MAX_ENTRIES;
            ui.dirty = true;
            if (flush() < 0)
                break;
            continue;
        }
        if (mode == MODE_BROWSE && ciel_widget_event(&ui, &event)) {
            if (flush() < 0)
                break;
            continue;
        }
        if (mode == MODE_CHOOSER) {
            file_menu(&event);
            if (flush() < 0)
                break;
            continue;
        }
        if (mode != MODE_BROWSE) {
            bool key = event.type == CIEL_GUI_KEY;
            int button = mode == MODE_LOCATION || key ? CIEL_DIALOG_WAIT :
                         ciel_dialog_event(prompt(), &event);
            if (button == CIEL_DIALOG_CANCEL || (key && (event.code == CIEL_KEY_ESCAPE ||
                (mode == MODE_PROPERTIES && event.code == CIEL_KEY_ENTER)))) {
                mode = MODE_BROWSE;
                ui.dirty = true;
            } else if (button == CIEL_DIALOG_ACCEPT || (key && event.code == CIEL_KEY_ENTER)) {
                finish_prompt();
            } else if (mode != MODE_DELETE && mode != MODE_PROPERTIES &&
                       ciel_input_event(&browser.edit, field(), form, sizeof(form), &event)) {
                ciel_box_t b = field();
                ciel_widget_invalidate(&ui, b.x, b.y, b.width, b.height);
            }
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
            if (!drag_moved && event.x >= 0 && browser.marked) {
                browser.marked = 0;
                ui.dirty = true;
            }
            int sidebar = sidebar_width(&browser, ui.width);
            if (drag_moved && drag_source < count &&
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
            if (event.mods & CIEL_MOD_CTRL) {
                if ((event.ch == 'a' || event.ch == 'A') && count) {
                    anchor = 0;
                    select_to(count - 1);
                } else if (event.code == CIEL_KEY_ENTER && selected < count &&
                    entries[selected].file.type == CIEL_DIRENT_DIR) {
                    char path[PATH_CAP];
                    join_path(entries[selected].file.name, path);
                    navigate(path, true);
                } else if ((event.ch == 'o' || event.ch == 'O') && selected < count &&
                           entries[selected].file.type == CIEL_DIRENT_FILE) {
                    join_path(entries[selected].file.name, form);
                    choose_document(form);
                } else if (event.ch == 'l' || event.ch == 'L')
                    on_action(&ui, ACTION_LOCATION, NULL);
                else if ((event.ch == 'f' || event.ch == 'F') && (event.mods & CIEL_MOD_SHIFT))
                    on_action(&ui, ACTION_SEARCH, NULL);
                else if (event.ch == 'f' || event.ch == 'F')
                    on_action(&ui, ACTION_FILTER, NULL);
                else if (event.ch == 'h' || event.ch == 'H')
                    on_action(&ui, ACTION_HIDDEN, NULL);
                else if (event.ch == 'c' || event.ch == 'C')
                    on_action(&ui, ACTION_COPY, NULL);
                else if (event.ch == 'x' || event.ch == 'X')
                    on_action(&ui, ACTION_CUT, NULL);
                else if (event.ch == 'v' || event.ch == 'V')
                    on_action(&ui, ACTION_PASTE, NULL);
                else if ((event.ch == 'n' || event.ch == 'N') && (event.mods & CIEL_MOD_SHIFT))
                    on_action(&ui, ACTION_NEW_FILE, NULL);
                else if (event.ch == 'n' || event.ch == 'N')
                    on_action(&ui, ACTION_NEW_DIR, NULL);
                else if ((event.ch == 't' || event.ch == 'T') && (event.mods & CIEL_MOD_SHIFT))
                    on_action(&ui, ACTION_TERMINAL, NULL);
                else if (event.ch == 't' || event.ch == 'T')
                    on_action(&ui, ACTION_NEW_TAB, NULL);
                else if (event.ch == 'w' || event.ch == 'W')
                    on_action(&ui, ACTION_CLOSE_TAB, NULL);
                else if (event.code == CIEL_KEY_TAB && tab_count > 1)
                    switch_tab((active_tab + 1) % tab_count);
                else if (event.ch == 'i' || event.ch == 'I')
                    on_action(&ui, ACTION_PROPERTIES, NULL);
                else if (event.ch == '1')
                    on_action(&ui, ACTION_DETAILS, NULL);
                else if (event.ch == '2')
                    on_action(&ui, ACTION_ICONS, NULL);
                else if (event.ch == '3')
                    on_action(&ui, ACTION_LIST, NULL);
                ui.dirty = true;
                if (flush() < 0)
                    break;
                continue;
            }
            if (event.code == CIEL_KEY_ESCAPE) {
                if (browser.marked) {
                    browser.marked = 0;
                    ui.dirty = true;
                } else if (*filter) {
                    filter[0] = 0;
                    browser.recursive = false;
                    page = selected = scroll = 0;
                    refresh();
                } else
                    break;
            } else if (event.code == CIEL_KEY_BACKSPACE) {
                on_action(&ui, ACTION_UP, NULL);
            } else if (event.code == CIEL_KEY_DELETE) {
                if ((event.mods & CIEL_MOD_SHIFT) && selected < count)
                    begin_prompt(MODE_DELETE,
                                 (browser.marked & (browser.marked - 1)) ? "Selected items" :
                                 entries[selected].file.name);
                else
                    on_action(&ui, ACTION_DELETE, NULL);
            } else if (event.code == CIEL_KEY_F2) {
                on_action(&ui, ACTION_RENAME, NULL);
            } else if (event.code == CIEL_KEY_F5) {
                on_action(&ui, ACTION_REFRESH, NULL);
            } else if (event.ch == 'e' || event.ch == 'E') {
                on_action(&ui, ACTION_EDIT, NULL);
            } else if (event.ch == 'r' || event.ch == 'R') {
                on_action(&ui, ACTION_REFRESH, NULL);
            } else {
                unsigned old = selected, old_page = page;
                if (more && selected + 1 == count &&
                    (event.code == CIEL_KEY_DOWN || event.code == CIEL_KEY_PAGEDOWN)) {
                    turn_page(true);
                } else if (page && !selected &&
                           (event.code == CIEL_KEY_UP || event.code == CIEL_KEY_PAGEUP)) {
                    turn_page(false);
                } else if (event.code == CIEL_KEY_UP && selected)
                    selected--;
                else if (event.code == CIEL_KEY_DOWN &&
                         selected + 1 < count)
                    selected++;
                else if (event.code == CIEL_KEY_PAGEUP)
                    selected = selected > visible_rows() ?
                               selected - visible_rows() : 0;
                else if (event.code == CIEL_KEY_PAGEDOWN)
                    selected = count ?
                        (selected + visible_rows() < count ?
                         selected + visible_rows() : count - 1) : 0;
                else if (event.code == CIEL_KEY_HOME)
                    selected = 0;
                else if (event.code == CIEL_KEY_END && count)
                    selected = count - 1;
                else if (event.code == CIEL_KEY_ENTER)
                    enter_selected();
                if (old != selected || old_page != page) {
                    if (count && old_page == page && (event.mods & CIEL_MOD_SHIFT) &&
                        event.code != CIEL_KEY_ENTER) {
                        if (!browser.marked)
                            anchor = old;
                        select_to(selected);
                    } else {
                        anchor = selected;
                        browser.marked = 0;
                    }
                }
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
