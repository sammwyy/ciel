#include <ciel/api.h>
#include <ciel/string.h>
#include <ciel/text.h>
#include <ciel/vt.h>
#include <stdbool.h>

/* Row numbers are relative to the oldest retained row. Resizing clips the
 * right edge rather than reinterpreting output that has already arrived. */
#define FALLBACK_ROWS 96u
#define SCROLLBACK_ROWS 512u
struct extra {
    uint8_t column, size;
    char bytes[30];
};
static struct row {
    char ch[CIEL_GUI_COLS];
    uint8_t color[CIEL_GUI_COLS];
    struct extra extra[2];
} fallback_screen[FALLBACK_ROWS], *screen = fallback_screen, *alternate;
static unsigned capacity = FALLBACK_ROWS;
static unsigned first, top, scrollback, x, y, cols, rows, color = 7;
static ciel_vt_t vt = CIEL_VT_INIT;
static int window, master, anchor = -1, selection;
static char pending[CIEL_CLIPBOARD_MAX + 64];
static unsigned queued;

static struct row *row(unsigned n)
{
    if (alternate)
        return alternate + n;
    return &screen[(first + n) % capacity];
}

static void forget(struct row *r, unsigned start, unsigned end)
{
    for (unsigned i = 0; i < 2; i++)
        if (r->extra[i].column >= start && r->extra[i].column < end)
            r->extra[i].size = 0;
}

static void erase(unsigned n, unsigned from)
{
    forget(row(n), from, CIEL_GUI_COLS);
    memset(row(n)->ch + from, ' ', CIEL_GUI_COLS - from);
    memset(row(n)->color + from, color, CIEL_GUI_COLS - from);
}

static void clear(void)
{
    first = top = scrollback = x = y = 0;
    anchor = -1;
    for (unsigned i = 0; i < (alternate ? CIEL_GUI_ROWS : capacity); i++)
        erase(i, 0);
}

static void resize(unsigned w, unsigned h)
{
    if (!w || !h)
        return;
    cols = w > CIEL_GUI_COLS ? CIEL_GUI_COLS : w;
    rows = h > CIEL_GUI_ROWS ? CIEL_GUI_ROWS : h;
    vt.upper = vt.lower = 0;
    if (alternate && y >= rows)
        y = rows - 1;
    if (y >= top + rows)
        top = y + 1 - rows;
    if (top + rows > capacity)
        top = capacity - rows;
    if (x >= cols)
        x = cols - 1;
    scrollback = 0;
    anchor = -1;
    ciel_tty(master, CIEL_TTY_RESIZE, (rows << 16) | cols);
}

static void switch_screen(bool enter)
{
    static ciel_vt_t primary;
    static unsigned saved_first, saved_top;
    if (enter) {
        size_t base = screen == fallback_screen ? 0 : capacity * sizeof(*screen);
        struct row *arena = ciel_resize_arena(base + CIEL_GUI_ROWS * sizeof(*alternate));
        if (!arena)
            return;
        if (screen != fallback_screen)
            screen = arena;
        alternate = (struct row *)((char *)arena + base);
        primary = vt;
        primary.x = x;
        primary.y = y - top;
        saved_first = first;
        saved_top = top;
        vt = (ciel_vt_t){.fg = 7, .alternate = 1};
        color = 7;
        clear();
    } else {
        alternate = NULL;
        size_t base = screen == fallback_screen ? 0 : capacity * sizeof(*screen);
        struct row *arena = ciel_resize_arena(base);
        if (screen != fallback_screen && arena)
            screen = arena;
        vt = primary;
        color = ciel_vt_color(&vt);
        first = saved_first;
        top = saved_top + rows > capacity ? capacity - rows : saved_top;
        x = vt.x < cols ? vt.x : cols - 1;
        y = top + (vt.y < rows ? vt.y : rows - 1);
        anchor = -1;
    }
}

static void shift_rows(void)
{
    unsigned count = vt.scroll > 0 ? vt.scroll : -vt.scroll;
    for (unsigned i = 0; i < vt.end - vt.first; i++) {
        unsigned dest = vt.scroll > 0 ? vt.first + i : vt.end - i - 1;
        if (i + count >= vt.end - vt.first)
            erase(top + dest, 0);
        else
            *row(top + dest) = *row(top + dest + vt.scroll);
    }
    x = vt.x;
    y = top + vt.y;
    anchor = -1;
}

static void newline(void)
{
    x = 0;
    if (++y < top + rows)
        return;
    if (y == capacity) {
        first = (first + 1) % capacity;
        y--;
    } else
        top++;
    erase(y, 0);
}

static void display(unsigned char c)
{
    switch (ciel_vt_feed(&vt, c, cols, rows, x, y - top)) {
    case CIEL_VT_TEXT: break;
    case CIEL_VT_ENTER: switch_screen(true); return;
    case CIEL_VT_LEAVE: switch_screen(false); return;
    case CIEL_VT_SCROLL: shift_rows(); return;
    case CIEL_VT_STYLE:
        color = ciel_vt_color(&vt);
        return;
    case CIEL_VT_MOVE:
        x = vt.x;
        y = top + vt.y;
        return;
    case CIEL_VT_ERASE:
        for (unsigned i = vt.first; i < vt.end;) {
            struct row *r = row(top + i / cols);
            unsigned start = i % cols, n = cols - start;
            if (n > vt.end - i)
                n = vt.end - i;
            memset(r->ch + start, ' ', n);
            forget(r, start, start + n);
            memset(r->color + start, color, n);
            i += n;
        }
        return;
    default: return;
    }
    if (c == '\n') {
        newline();
        return;
    }
    if (c == '\r') {
        x = 0;
        return;
    }
    if (c == '\b') {
        if (x)
            x--;
        else if (y > top) {
            y--;
            x = cols - 1;
        }
        forget(row(y), x, x+1);
        row(y)->ch[x] = ' ';
        return;
    }
    if (c == '\t') {
        unsigned count = 8 - x % 8;
        while (count--)
            display(' ');
        return;
    }
    if (c < 32)
        return;
    if (x == cols)
        display('\n');
    forget(row(y), x, x+1);
    row(y)->ch[x] = c;
    row(y)->color[x++] = color;
}

/* The video ABI has one byte per cell. Keep a small UTF-8 sidecar for
 * clipboard selection without widening the entire scrollback buffer. */
static void display_scalar(uint32_t cp)
{
    static ciel_cluster_t state;
    static int truncated;
    if (cp < 32 || cp == 127) {
        state = (ciel_cluster_t){0};
        display(cp);
        return;
    }
    int first_scalar = ciel_cluster_feed(&state, cp);
    if (first_scalar) {
        truncated = 0;
        display(cp < 128 || (cp >= 160 && cp <= 255) ? cp : '?');
        if (cp < 128 || (cp >= 160 && cp <= 255))
            return;
    }
    if (!x || truncated)
        return;
    struct row *r = row(y);
    struct extra *slot = NULL;
    for (unsigned i = 0; i < 2; i++) {
        if (r->extra[i].size && r->extra[i].column == x-1) {
            slot = &r->extra[i];
            break;
        }
        if (!r->extra[i].size)
            slot = &r->extra[i];
    }
    if (!slot) {
        truncated = 1;
        return;
    }
    if (!slot->size) {
        slot->column = x-1;
        if (!first_scalar)
            slot->size = ciel_utf8_encode((uint8_t)r->ch[x-1], slot->bytes);
    }
    char bytes[4];
    unsigned n = ciel_utf8_encode(cp, bytes);
    if (n > sizeof(slot->bytes) - slot->size) {
        slot->size = 0;
        truncated = 1;
        return;
    }
    memcpy(slot->bytes + slot->size, bytes, n);
    slot->size += n;
}

static bool selected(int at)
{
    return anchor >= 0 && ((at >= anchor && at <= selection) || (at >= selection && at <= anchor));
}

static void present(void)
{
    char cells[CIEL_GUI_TEXT_SIZE];
    uint8_t colors[CIEL_GUI_TEXT_SIZE];
    for (unsigned r = 0; r < rows; r++) {
        unsigned line = top - scrollback + r;
        for (unsigned i = 0; i < cols; i++) {
            unsigned at = r * cols + i;
            cells[at] = row(line)->ch[i];
            bool cursor = !vt.hidden && !scrollback && line == y && i == (x == cols ? x - 1 : x);
            colors[at] = selected(at) ? CIEL_CELL_SELECTION : cursor ? CIEL_CELL_CURSOR : row(line)->color[i];
        }
    }
    ciel_gui_cells(window, cells, colors, cols, rows);
}

static void copy(void)
{
    char buf[CIEL_CLIPBOARD_MAX];
    unsigned n = 0;
    for (unsigned i = 0; i < rows * cols && n < sizeof(buf); i++) {
        if (!selected(i))
            continue;
        if (n && !(i % cols)) {
            while (n && buf[n - 1] == ' ')
                n--;
            buf[n++] = '\n';
        }
        char encoded[4];
        struct row *r = row(top - scrollback + i / cols);
        unsigned bytes = ciel_utf8_encode((uint8_t)r->ch[i % cols], encoded);
        const char *data = encoded;
        for (unsigned j = 0; j < 2; j++)
            if (r->extra[j].size && r->extra[j].column == i % cols) {
                bytes = r->extra[j].size;
                data = r->extra[j].bytes;
            }
        if (bytes > sizeof(buf) - n)
            break;
        memcpy(buf+n, data, bytes);
        n += bytes;
    }
    if (n)
        ciel_clipboard_set(buf, n, CIEL_CLIPBOARD_TEXT);
}

static void page(int delta)
{
    int pos = (int)scrollback + delta;
    scrollback = pos < 0 ? 0 : (unsigned)pos > top ? top : (unsigned)pos;
    anchor = -1;
}

static void key(ciel_gui_event_t e)
{
    char c = e.ch;
    if (e.code == CIEL_KEY_PAGEUP || e.code == CIEL_KEY_PAGEDOWN) {
        page(e.code == CIEL_KEY_PAGEUP ? (int)rows : -(int)rows);
        return;
    }
    if ((e.mods & CIEL_MOD_CTRL) && (c | 32) >= 'a' && (c | 32) <= 'z') {
        c &= 31;
        if (c == 3 && (e.mods & CIEL_MOD_SHIFT)) {
            copy();
            anchor = -1;
            return;
        }
        if (c == 22) {
            unsigned kind;
            int n = ciel_clipboard_get(pending + queued, sizeof(pending) - queued, &kind);
            if (n > 0 && kind == CIEL_CLIPBOARD_TEXT) {
                if (!pending[queued + n - 1])
                    n--;
                queued += n;
            }
            return;
        }
    } else if (e.code == CIEL_KEY_DELETE)
        c = 4;
    else if (e.code && e.code < 32)
        c = e.code;
    scrollback = 0;
    anchor = -1;
    if (queued + 3 > sizeof(pending))
        return;
    if (e.code >= CIEL_KEY_UP && e.code <= CIEL_KEY_END) {
        pending[queued++] = 27;
        pending[queued++] = '[';
        c = "ABDCHF"[e.code - CIEL_KEY_UP];
    }
    if (c)
        pending[queued++] = c;
}

int main(int argc, char **argv)
{
    int pair[2];
    if (ciel_pty(pair))
        return 1;
    master = pair[0];
    window = ciel_gui_open("Terminal", 500, 320);
    if (window < 0)
        return 1;
    ciel_gui_size_t area;
    if (ciel_gui_surface_size(window, &area))
        return 1;
    struct row *expanded = ciel_resize_arena(SCROLLBACK_ROWS * sizeof(*screen));
    if (expanded) {
        screen = expanded;
        capacity = SCROLLBACK_ROWS;
    }
    clear();
    resize(area.width / 8, area.height / 16);
    bool execute = argc == 3 && !strcmp(argv[1], "-e");
    ciel_utf8_stream_t stream = {0};
    const char *args[] = {"/system/bin/shell.elf", "-i", execute ? argv[2] : NULL};
    ciel_spawn_io_t io = {{pair[1], pair[1], pair[1]}, -1};
    char cwd[CIEL_PATH_MAX];
    ciel_dirent_t dinfo;
    if (argc == 2 && ciel_stat(argv[1], &dinfo) == 1 && dinfo.type == CIEL_DIRENT_DIR)
        ciel_chdir(argv[1]);
    else if (!ciel_path(CIEL_PATH_CWD, NULL, cwd, sizeof(cwd)) && !strcmp(cwd, "/") &&
             !ciel_path(CIEL_PATH_HOME, NULL, cwd, sizeof(cwd)))
        ciel_chdir(cwd);
    int pid = ciel_spawn_io(args[0], execute ? 3 : 1, args, &io);
    ciel_close(pair[1]);
    if (pid < 1)
        return 1;
    ciel_wait_item_t sources[] = {
        { CIEL_WAIT_WINDOW, window, CIEL_EVENT, 0 },
        { CIEL_WAIT_FD, master, CIEL_READABLE, 0 },
        { CIEL_WAIT_PROCESS, pid, CIEL_EXITED, 0 },
    };
    for (;;) {
        sources[1].events = CIEL_READABLE | (queued ? CIEL_WRITABLE : 0);
        if (ciel_wait_many(sources, 3, CIEL_WAIT_FOREVER) < 1)
            break;
        ciel_gui_event_t e = {0};
        if (sources[0].ready && (ciel_gui_event(window, &e) != 1 || e.type == CIEL_GUI_CLOSE))
            break;
        if (e.type == CIEL_GUI_KEY)
            key(e);
        if (e.type == CIEL_GUI_RESIZE)
            resize(e.x, e.y);
        if (e.type == CIEL_GUI_MOUSE) {
            if (e.ch)
                page((int)e.ch * 3);
            else if (e.x >= 0 && e.y >= 0 && (unsigned)e.x / 8 < cols &&
                     (unsigned)e.y / 16 < rows) {
                int at = (e.y / 16) * cols + e.x / 8;
                if (e.code & 1)
                    selection = anchor = at;
                if (e.mods & 1)
                    selection = at;
                if (e.code & 2) {
                    if (anchor >= 0 && anchor != selection) {
                        copy();
                        anchor = -1;
                    } else {
                        key((ciel_gui_event_t){.ch = 'v', .mods = CIEL_MOD_CTRL});
                    }
                }
            }
        }
        while (queued) {
            int n = ciel_write(master, pending, queued);
            if (n <= 0)
                break;
            queued -= n;
            memmove(pending, pending + n, queued);
        }
        char buf[1024];
        int n;
        while ((n = ciel_read(master, buf, sizeof(buf))) > 0)
            for (int i = 0; i < n; i++) {
                uint32_t cells[2];
                unsigned count = ciel_utf8_feed(&stream, (uint8_t)buf[i], cells);
                for (unsigned j = 0; j < count; j++)
                    display_scalar(cells[j]);
            }
        if (!n || sources[2].ready)
            break;
        present();
    }
    ciel_close(master);
    ciel_wait(pid, NULL);
    return 0;
}
