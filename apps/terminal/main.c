#include <ciel/api.h>
#include <ciel/string.h>
#include <ciel/text.h>
#include <ciel/vt.h>
#include <stdbool.h>

/* Row numbers are relative to the oldest retained row. Resizing clips the
 * right edge rather than reinterpreting output that has already arrived. */
#define FALLBACK_ROWS 96u
#define TAB_SCROLL_ROWS 128u
#define MAX_TABS 4u

enum {
    PAL_CLASSIC = 0,
    PAL_DARK,
    PAL_SOLARIZED,
    PAL_RETRO_GREEN,
    PAL_RETRO_AMBER,
    PAL_COUNT
};

static const char *const palette_names[PAL_COUNT] = {
    "Classic", "Dark", "Solarized", "Retro Green", "Retro Amber"
};

struct extra {
    uint8_t column, size;
    char bytes[30];
};
struct row {
    char ch[CIEL_GUI_COLS];
    uint8_t color[CIEL_GUI_COLS];
    struct extra extra[2];
};

typedef struct {
    bool active;
    int master, pid;
    struct row *screen;
    struct row *alternate;
    unsigned capacity;
    unsigned first, top, scrollback, x, y, color;
    ciel_vt_t vt;
    ciel_vt_t saved_primary;
    unsigned saved_first, saved_top;
    ciel_utf8_stream_t stream;
    ciel_cluster_t cluster;
    int truncated;
    int anchor, selection;
    char pending[CIEL_CLIPBOARD_MAX + 64];
    unsigned queued;
    char label[24];
} term_tab_t;

static struct row fallback_screen[FALLBACK_ROWS];
static struct row *arena_base;
static size_t arena_rows;
static term_tab_t tabs[MAX_TABS];
static unsigned tab_count, active_tab, palette_id;
static unsigned cols, rows, win_cols, win_rows;
static int window;
static char initial_cwd[CIEL_PATH_MAX];

static bool has_tabbar(void)
{
    return tab_count > 1 || palette_id != PAL_CLASSIC;
}

static unsigned pty_rows(void)
{
    unsigned top_bar = has_tabbar() ? 1 : 0;
    return win_rows > top_bar ? win_rows - top_bar : 1;
}

static struct row *tab_row(term_tab_t *t, unsigned n)
{
    if (t->alternate)
        return t->alternate + n;
    return &t->screen[(t->first + n) % t->capacity];
}

static void forget(struct row *r, unsigned start, unsigned end)
{
    for (unsigned i = 0; i < 2; i++)
        if (r->extra[i].column >= start && r->extra[i].column < end)
            r->extra[i].size = 0;
}

static void erase_row(term_tab_t *t, unsigned n, unsigned from)
{
    struct row *r = tab_row(t, n);
    forget(r, from, CIEL_GUI_COLS);
    memset(r->ch + from, ' ', CIEL_GUI_COLS - from);
    memset(r->color + from, (uint8_t)t->color, CIEL_GUI_COLS - from);
}

static void clear_tab(term_tab_t *t)
{
    t->first = t->top = t->scrollback = t->x = t->y = 0;
    t->anchor = -1;
    unsigned lim = t->alternate ? CIEL_GUI_ROWS : t->capacity;
    for (unsigned i = 0; i < lim; i++)
        erase_row(t, i, 0);
}

static void resize_tab(term_tab_t *t, unsigned w, unsigned h)
{
    if (!w || !h || !t->active)
        return;
    t->vt.upper = t->vt.lower = 0;
    if (t->alternate && t->y >= h)
        t->y = h - 1;
    if (t->y >= t->top + h)
        t->top = t->y + 1 - h;
    if (t->top + h > t->capacity)
        t->top = t->capacity > h ? t->capacity - h : 0;
    if (t->x >= w)
        t->x = w - 1;
    t->scrollback = 0;
    t->anchor = -1;
    ciel_tty(t->master, CIEL_TTY_RESIZE, (h << 16) | w);
}

static void resize_all(unsigned w, unsigned h)
{
    if (!w || !h)
        return;
    win_cols = w > CIEL_GUI_COLS ? CIEL_GUI_COLS : w;
    win_rows = h > CIEL_GUI_ROWS ? CIEL_GUI_ROWS : h;
    cols = win_cols;
    rows = pty_rows();
    for (unsigned i = 0; i < tab_count; i++)
        resize_tab(&tabs[i], cols, rows);
}

static void switch_screen(term_tab_t *t, bool enter)
{
    if (enter) {
        if (t->alternate)
            return;
        size_t need = arena_rows + CIEL_GUI_ROWS;
        struct row *mem = ciel_resize_arena(need * sizeof(struct row));
        if (!mem)
            return;
        ptrdiff_t delta = arena_base ? (mem - arena_base) : 0;
        if (arena_base && delta != 0) {
            for (unsigned i = 0; i < tab_count; i++) {
                if (tabs[i].screen != fallback_screen)
                    tabs[i].screen += delta;
                if (tabs[i].alternate)
                    tabs[i].alternate += delta;
            }
        }
        arena_base = mem;
        t->alternate = arena_base + arena_rows;
        arena_rows = need;
        t->saved_primary = t->vt;
        t->saved_primary.x = t->x;
        t->saved_primary.y = t->y - t->top;
        t->saved_first = t->first;
        t->saved_top = t->top;
        t->vt = (ciel_vt_t){.fg = 7, .alternate = 1};
        t->color = 7;
        clear_tab(t);
    } else {
        t->alternate = NULL;
        t->vt = t->saved_primary;
        t->color = ciel_vt_color(&t->vt);
        t->first = t->saved_first;
        t->top = t->saved_top + rows > t->capacity ? (t->capacity > rows ? t->capacity - rows : 0) : t->saved_top;
        t->x = t->vt.x < cols ? t->vt.x : cols - 1;
        t->y = t->top + (t->vt.y < rows ? t->vt.y : rows - 1);
        t->anchor = -1;
    }
}

static void shift_rows(term_tab_t *t)
{
    unsigned count = t->vt.scroll > 0 ? (unsigned)t->vt.scroll : (unsigned)(-t->vt.scroll);
    for (unsigned i = 0; i < t->vt.end - t->vt.first; i++) {
        unsigned dest = t->vt.scroll > 0 ? t->vt.first + i : t->vt.end - i - 1;
        if (i + count >= t->vt.end - t->vt.first)
            erase_row(t, t->top + dest, 0);
        else
            *tab_row(t, t->top + dest) = *tab_row(t, (unsigned)((int)(t->top + dest) + t->vt.scroll));
    }
    t->x = t->vt.x;
    t->y = t->top + t->vt.y;
    t->anchor = -1;
}

static void newline(term_tab_t *t)
{
    t->x = 0;
    if (++t->y < t->top + rows)
        return;
    if (t->y == t->capacity) {
        t->first = (t->first + 1) % t->capacity;
        t->y--;
    } else
        t->top++;
    erase_row(t, t->y, 0);
}

static void display(term_tab_t *t, unsigned char c)
{
    switch (ciel_vt_feed(&t->vt, c, cols, rows, t->x, t->y - t->top)) {
    case CIEL_VT_TEXT: break;
    case CIEL_VT_ENTER: switch_screen(t, true); return;
    case CIEL_VT_LEAVE: switch_screen(t, false); return;
    case CIEL_VT_SCROLL: shift_rows(t); return;
    case CIEL_VT_STYLE:
        t->color = ciel_vt_color(&t->vt);
        return;
    case CIEL_VT_MOVE:
        t->x = t->vt.x;
        t->y = t->top + t->vt.y;
        return;
    case CIEL_VT_ERASE:
        for (unsigned i = t->vt.first; i < t->vt.end;) {
            struct row *r = tab_row(t, t->top + i / cols);
            unsigned start = i % cols, n = cols - start;
            if (n > t->vt.end - i)
                n = t->vt.end - i;
            memset(r->ch + start, ' ', n);
            forget(r, start, start + n);
            memset(r->color + start, (uint8_t)t->color, n);
            i += n;
        }
        return;
    default: return;
    }
    if (c == '\n') {
        newline(t);
        return;
    }
    if (c == '\r') {
        t->x = 0;
        return;
    }
    if (c == '\b') {
        if (t->x)
            t->x--;
        else if (t->y > t->top) {
            t->y--;
            t->x = cols - 1;
        }
        forget(tab_row(t, t->y), t->x, t->x + 1);
        tab_row(t, t->y)->ch[t->x] = ' ';
        return;
    }
    if (c == '\t') {
        unsigned count = 8 - t->x % 8;
        while (count--)
            display(t, ' ');
        return;
    }
    if (c < 32)
        return;
    if (t->x == cols)
        display(t, '\n');
    forget(tab_row(t, t->y), t->x, t->x + 1);
    tab_row(t, t->y)->ch[t->x] = (char)c;
    tab_row(t, t->y)->color[t->x++] = (uint8_t)t->color;
}

static void display_scalar(term_tab_t *t, uint32_t cp)
{
    if (cp < 32 || cp == 127) {
        t->cluster = (ciel_cluster_t){0};
        display(t, (unsigned char)cp);
        return;
    }
    int first_scalar = ciel_cluster_feed(&t->cluster, cp);
    if (first_scalar) {
        t->truncated = 0;
        display(t, (unsigned char)(cp < 128 || (cp >= 160 && cp <= 255) ? cp : '?'));
        if (cp < 128 || (cp >= 160 && cp <= 255))
            return;
    }
    if (!t->x || t->truncated)
        return;
    struct row *r = tab_row(t, t->y);
    struct extra *slot = NULL;
    for (unsigned i = 0; i < 2; i++) {
        if (r->extra[i].size && r->extra[i].column == t->x - 1) {
            slot = &r->extra[i];
            break;
        }
        if (!r->extra[i].size)
            slot = &r->extra[i];
    }
    if (!slot) {
        t->truncated = 1;
        return;
    }
    if (!slot->size) {
        slot->column = (uint8_t)(t->x - 1);
        if (!first_scalar)
            slot->size = (uint8_t)ciel_utf8_encode((uint8_t)r->ch[t->x - 1], slot->bytes);
    }
    char bytes[4];
    unsigned n = ciel_utf8_encode(cp, bytes);
    if (n > sizeof(slot->bytes) - slot->size) {
        slot->size = 0;
        t->truncated = 1;
        return;
    }
    memcpy(slot->bytes + slot->size, bytes, n);
    slot->size = (uint8_t)(slot->size + n);
}

static bool selected(const term_tab_t *t, int at)
{
    return t->anchor >= 0 && ((at >= t->anchor && at <= t->selection) ||
                              (at >= t->selection && at <= t->anchor));
}

static uint8_t remap_color(uint8_t attr)
{
    if (attr == CIEL_CELL_SELECTION || attr == CIEL_CELL_CURSOR || palette_id == PAL_CLASSIC)
        return attr;
    uint8_t fg = attr & 15, bg = attr >> 4;
    if (palette_id == PAL_DARK) {
        if (fg == 7) fg = 15;
        if (fg == 8) fg = 7;
        return (uint8_t)((bg << 4) | fg);
    }
    if (palette_id == PAL_SOLARIZED) {
        static const uint8_t map[16] = {0, 1, 6, 3, 4, 5, 14, 15, 8, 9, 10, 11, 12, 13, 6, 15};
        return (uint8_t)((bg << 4) | map[fg]);
    }
    if (palette_id == PAL_RETRO_GREEN) {
        uint8_t g = (fg == 0) ? 0 : (fg >= 8 ? 10 : 2);
        return (uint8_t)((bg << 4) | g);
    }
    /* PAL_RETRO_AMBER */
    uint8_t a = (fg == 0) ? 0 : (fg >= 8 ? 11 : 3);
    return (uint8_t)((bg << 4) | a);
}

static void present(void)
{
    char cells[CIEL_GUI_TEXT_SIZE];
    uint8_t colors[CIEL_GUI_TEXT_SIZE];
    unsigned top_bar = has_tabbar() ? 1 : 0;
    if (top_bar) {
        memset(cells, ' ', win_cols);
        memset(colors, 0x08, win_cols);
        unsigned pos = 0;
        for (unsigned i = 0; i < tab_count && pos < win_cols; i++) {
            char item[32];
            size_t n = 0;
            item[n++] = ' ';
            item[n++] = (char)('1' + i);
            item[n++] = ':';
            n += ciel_strlcpy(item + n, tabs[i].label, sizeof(item) - n);
            if (n + 1 < sizeof(item)) item[n++] = ' ';
            item[n] = '\0';
            uint8_t attr = (i == active_tab) ? CIEL_CELL_SELECTION : 0x07;
            for (unsigned j = 0; j < n && pos < win_cols; j++, pos++) {
                cells[pos] = item[j];
                colors[pos] = attr;
            }
            if (pos < win_cols) {
                cells[pos] = ' ';
                colors[pos++] = 0x08;
            }
        }
        const char *pname = palette_names[palette_id];
        unsigned plen = (unsigned)strlen(pname);
        if (pos + plen + 2 < win_cols) {
            unsigned rx = win_cols - plen - 1;
            for (unsigned j = 0; j < plen; j++) {
                cells[rx + j] = pname[j];
                colors[rx + j] = remap_color(14);
            }
        }
    }
    term_tab_t *t = &tabs[active_tab];
    for (unsigned r = 0; r < rows && r + top_bar < win_rows; r++) {
        unsigned line = t->top - t->scrollback + r;
        struct row *src = tab_row(t, line);
        for (unsigned i = 0; i < cols; i++) {
            unsigned dst = (r + top_bar) * win_cols + i;
            unsigned at = r * cols + i;
            cells[dst] = src->ch[i];
            bool cursor = !t->vt.hidden && !t->scrollback && line == t->y &&
                          i == (t->x == cols ? t->x - 1 : t->x);
            colors[dst] = selected(t, (int)at) ? CIEL_CELL_SELECTION
                          : cursor             ? CIEL_CELL_CURSOR
                                               : remap_color(src->color[i]);
        }
    }
    ciel_gui_cells(window, cells, colors, win_cols, win_rows);
}

static void copy(term_tab_t *t)
{
    char buf[CIEL_CLIPBOARD_MAX];
    unsigned n = 0;
    for (unsigned i = 0; i < rows * cols && n < sizeof(buf); i++) {
        if (!selected(t, (int)i))
            continue;
        if (n && !(i % cols)) {
            while (n && buf[n - 1] == ' ')
                n--;
            buf[n++] = '\n';
        }
        char encoded[4];
        struct row *r = tab_row(t, t->top - t->scrollback + i / cols);
        unsigned bytes = ciel_utf8_encode((uint8_t)r->ch[i % cols], encoded);
        const char *data = encoded;
        for (unsigned j = 0; j < 2; j++)
            if (r->extra[j].size && r->extra[j].column == i % cols) {
                bytes = r->extra[j].size;
                data = r->extra[j].bytes;
            }
        if (bytes > sizeof(buf) - n)
            break;
        memcpy(buf + n, data, bytes);
        n += bytes;
    }
    if (n)
        ciel_clipboard_set(buf, n, CIEL_CLIPBOARD_TEXT);
}

static void page(term_tab_t *t, int delta)
{
    int pos = (int)t->scrollback + delta;
    t->scrollback = pos < 0 ? 0 : (unsigned)pos > t->top ? t->top : (unsigned)pos;
    t->anchor = -1;
}

static bool open_tab(const char *exec_cmd)
{
    if (tab_count >= MAX_TABS)
        return false;
    int pair[2];
    if (ciel_pty(pair))
        return false;
    term_tab_t *t = &tabs[tab_count];
    memset(t, 0, sizeof(*t));
    size_t want_rows = tab_count == 0 ? 256u : TAB_SCROLL_ROWS;
    struct row *mem = ciel_resize_arena((arena_rows + want_rows) * sizeof(struct row));
    if (mem) {
        ptrdiff_t delta = arena_base ? (mem - arena_base) : 0;
        if (arena_base && delta != 0) {
            for (unsigned i = 0; i < tab_count; i++) {
                if (tabs[i].screen != fallback_screen)
                    tabs[i].screen += delta;
                if (tabs[i].alternate)
                    tabs[i].alternate += delta;
            }
        }
        arena_base = mem;
        t->screen = arena_base + arena_rows;
        t->capacity = (unsigned)want_rows;
        arena_rows += want_rows;
    } else if (tab_count == 0) {
        t->screen = fallback_screen;
        t->capacity = FALLBACK_ROWS;
    } else {
        ciel_close(pair[0]);
        ciel_close(pair[1]);
        return false;
    }
    t->master = pair[0];
    t->color = 7;
    t->vt = (ciel_vt_t)CIEL_VT_INIT;
    t->anchor = -1;
    t->active = true;
    ciel_strlcpy(t->label, exec_cmd ? "cmd" : "shell", sizeof(t->label));
    clear_tab(t);

    if (*initial_cwd)
        ciel_chdir(initial_cwd);
    const char *args[] = {"/system/bin/shell.elf", "-i", exec_cmd};
    ciel_spawn_io_t io = {{pair[1], pair[1], pair[1]}, -1};
    int pid = ciel_spawn_io(args[0], exec_cmd ? 3 : 1, args, &io);
    ciel_close(pair[1]);
    if (pid < 1) {
        ciel_close(pair[0]);
        t->active = false;
        return false;
    }
    t->pid = pid;
    tab_count++;
    active_tab = tab_count - 1;
    rows = pty_rows();
    for (unsigned i = 0; i < tab_count; i++)
        resize_tab(&tabs[i], cols, rows);
    return true;
}

static void close_tab(unsigned idx)
{
    if (idx >= tab_count)
        return;
    ciel_close(tabs[idx].master);
    ciel_wait(tabs[idx].pid, NULL);
    for (unsigned i = idx; i + 1 < tab_count; i++)
        tabs[i] = tabs[i + 1];
    tab_count--;
    if (tab_count == 0)
        return;
    if (active_tab >= tab_count)
        active_tab = tab_count - 1;
    rows = pty_rows();
    for (unsigned i = 0; i < tab_count; i++)
        resize_tab(&tabs[i], cols, rows);
}

static void cycle_palette(void)
{
    palette_id = (palette_id + 1) % PAL_COUNT;
    rows = pty_rows();
    for (unsigned i = 0; i < tab_count; i++)
        resize_tab(&tabs[i], cols, rows);
}

static void key(ciel_gui_event_t e)
{
    term_tab_t *t = &tabs[active_tab];
    char c = e.ch;
    if ((e.mods & CIEL_MOD_CTRL) && e.code == CIEL_KEY_TAB && tab_count > 1) {
        active_tab = (active_tab + 1) % tab_count;
        return;
    }
    if (e.code == CIEL_KEY_PAGEUP || e.code == CIEL_KEY_PAGEDOWN) {
        page(t, e.code == CIEL_KEY_PAGEUP ? (int)rows : -(int)rows);
        return;
    }
    if ((e.mods & CIEL_MOD_CTRL) && (e.mods & CIEL_MOD_SHIFT)) {
        char lo = (char)(c | 32);
        if (lo == 't') { open_tab(NULL); return; }
        if (lo == 'w') { close_tab(active_tab); return; }
        if (lo == 'p') { cycle_palette(); return; }
    }
    if ((e.mods & CIEL_MOD_CTRL) && (c | 32) >= 'a' && (c | 32) <= 'z') {
        c &= 31;
        if (c == 3 && (e.mods & CIEL_MOD_SHIFT)) {
            copy(t);
            t->anchor = -1;
            return;
        }
        if (c == 22) {
            unsigned kind;
            int n = ciel_clipboard_get(t->pending + t->queued, sizeof(t->pending) - t->queued, &kind);
            if (n > 0 && kind == CIEL_CLIPBOARD_TEXT) {
                if (!t->pending[t->queued + n - 1])
                    n--;
                t->queued += (unsigned)n;
            }
            return;
        }
    } else if (e.code == CIEL_KEY_DELETE)
        c = 4;
    else if (e.code && e.code < 32)
        c = (char)e.code;
    t->scrollback = 0;
    t->anchor = -1;
    if (t->queued + 3 > sizeof(t->pending))
        return;
    if (e.code >= CIEL_KEY_UP && e.code <= CIEL_KEY_END) {
        t->pending[t->queued++] = 27;
        t->pending[t->queued++] = '[';
        c = "ABDCHF"[e.code - CIEL_KEY_UP];
    }
    if (c)
        t->pending[t->queued++] = c;
}

int main(int argc, char **argv)
{
    window = ciel_gui_open("Terminal", 500, 320);
    if (window < 0)
        return 1;
    ciel_gui_size_t area;
    if (ciel_gui_surface_size(window, &area))
        return 1;
    win_cols = area.width / 8;
    win_rows = area.height / 16;
    if (win_cols > CIEL_GUI_COLS) win_cols = CIEL_GUI_COLS;
    if (win_rows > CIEL_GUI_ROWS) win_rows = CIEL_GUI_ROWS;
    cols = win_cols;
    rows = win_rows;

    ciel_dirent_t dinfo;
    char script_cmd[CIEL_PATH_MAX + 16];
    const char *launch_cmd = NULL;
    if (argc == 2 && ciel_stat(argv[1], &dinfo) == 1) {
        if (dinfo.type == CIEL_DIRENT_DIR) {
            ciel_strlcpy(initial_cwd, argv[1], sizeof(initial_cwd));
        } else if (dinfo.type == CIEL_DIRENT_FILE) {
            char full[CIEL_PATH_MAX];
            if (ciel_path(CIEL_PATH_CWD, argv[1], full, sizeof(full)) != 0)
                ciel_strlcpy(full, argv[1], sizeof(full));
            ciel_strlcpy(initial_cwd, full, sizeof(initial_cwd));
            char *slash = NULL;
            for (char *p = initial_cwd; *p; p++)
                if (*p == '/')
                    slash = p;
            if (slash)
                *(slash == initial_cwd ? slash + 1 : slash) = '\0';
            size_t pos = ciel_strlcpy(script_cmd, "source '", sizeof(script_cmd));
            for (const char *p = full; *p && pos + 2 < sizeof(script_cmd); p++)
                if (*p != '\'')
                    script_cmd[pos++] = *p;
            if (pos + 2 <= sizeof(script_cmd)) {
                script_cmd[pos++] = '\'';
                script_cmd[pos] = '\0';
            }
            launch_cmd = script_cmd;
        }
    } else if (!ciel_path(CIEL_PATH_CWD, NULL, initial_cwd, sizeof(initial_cwd)) &&
               !strcmp(initial_cwd, "/"))
        ciel_path(CIEL_PATH_HOME, NULL, initial_cwd, sizeof(initial_cwd));

    bool execute = argc == 3 && !strcmp(argv[1], "-e");
    if (!open_tab(execute ? argv[2] : launch_cmd))
        return 1;

    while (tab_count > 0) {
        ciel_wait_item_t sources[1 + 2 * MAX_TABS];
        unsigned sc = 0;
        sources[sc++] = (ciel_wait_item_t){CIEL_WAIT_WINDOW, window, CIEL_EVENT, 0};
        for (unsigned i = 0; i < tab_count; i++) {
            sources[sc++] = (ciel_wait_item_t){
                CIEL_WAIT_FD, tabs[i].master,
                CIEL_READABLE | (tabs[i].queued ? CIEL_WRITABLE : 0), 0
            };
            sources[sc++] = (ciel_wait_item_t){CIEL_WAIT_PROCESS, tabs[i].pid, CIEL_EXITED, 0};
        }
        if (ciel_wait_many(sources, sc, CIEL_WAIT_FOREVER) < 1)
            break;

        ciel_gui_event_t e = {0};
        if (sources[0].ready && (ciel_gui_event(window, &e) != 1 || e.type == CIEL_GUI_CLOSE))
            break;
        if (e.type == CIEL_GUI_KEY)
            key(e);
        if (tab_count == 0)
            break;
        if (e.type == CIEL_GUI_RESIZE)
            resize_all((unsigned)e.x, (unsigned)e.y);
        if (e.type == CIEL_GUI_MOUSE) {
            term_tab_t *t = &tabs[active_tab];
            unsigned top_bar = has_tabbar() ? 1 : 0;
            if (e.ch) {
                page(t, (int)e.ch * 3);
            } else if (top_bar && e.y >= 0 && e.y < 16 && (e.code & 1)) {
                unsigned cx = (unsigned)e.x / 8, pos = 0;
                bool hit = false;
                for (unsigned i = 0; i < tab_count; i++) {
                    unsigned w = (unsigned)strlen(tabs[i].label) + 4;
                    if (cx >= pos && cx < pos + w) {
                        active_tab = i;
                        hit = true;
                        break;
                    }
                    pos += w + 1;
                }
                if (!hit && cx + 14 >= win_cols)
                    cycle_palette();
            } else if (e.x >= 0 && e.y >= (int)(top_bar * 16) &&
                       (unsigned)e.x / 8 < cols &&
                       (unsigned)(e.y / 16 - (int)top_bar) < rows) {
                int at = (e.y / 16 - (int)top_bar) * (int)cols + e.x / 8;
                if (e.code & 1)
                    t->selection = t->anchor = at;
                if (e.mods & 1)
                    t->selection = at;
                if (e.code & 2) {
                    if (t->anchor >= 0 && t->anchor != t->selection) {
                        copy(t);
                        t->anchor = -1;
                    } else {
                        key((ciel_gui_event_t){.ch = 'v', .mods = CIEL_MOD_CTRL});
                    }
                }
            }
        }

        for (unsigned i = 0; i < tab_count;) {
            term_tab_t *t = &tabs[i];
            while (t->queued) {
                int n = ciel_write(t->master, t->pending, t->queued);
                if (n <= 0)
                    break;
                t->queued -= (unsigned)n;
                memmove(t->pending, t->pending + n, t->queued);
            }
            char buf[1024];
            int n;
            while ((n = ciel_read(t->master, buf, sizeof(buf))) > 0)
                for (int k = 0; k < n; k++) {
                    uint32_t out_cp[2];
                    unsigned cnt = ciel_utf8_feed(&t->stream, (uint8_t)buf[k], out_cp);
                    for (unsigned j = 0; j < cnt; j++)
                        display_scalar(t, out_cp[j]);
                }
            bool exited = (!n || sources[1 + i * 2 + 1].ready);
            if (exited) {
                close_tab(i);
                continue;
            }
            i++;
        }
        if (tab_count > 0)
            present();
    }

    while (tab_count > 0)
        close_tab(0);
    return 0;
}
