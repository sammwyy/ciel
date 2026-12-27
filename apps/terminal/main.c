#include <ciel/api.h>
#include <ciel/string.h>
#include <ciel/text.h>
#include <stdbool.h>

/* Row numbers are relative to the oldest retained row. Resizing clips the
 * right edge rather than reinterpreting output that has already arrived. */
#define ROWS 96u
static struct row {
    char ch[CIEL_GUI_COLS];
    uint8_t color[CIEL_GUI_COLS];
} screen[ROWS];
static unsigned first, top, scrollback, x, y, cols, rows, color = 7;
static int window, master, anchor = -1, selection;
static char pending[CIEL_CLIPBOARD_MAX + 64];
static unsigned queued;

static struct row *row(unsigned n)
{
    return &screen[(first + n) % ROWS];
}

static void erase(unsigned n, unsigned from)
{
    memset(row(n)->ch + from, ' ', CIEL_GUI_COLS - from);
    memset(row(n)->color + from, 7, CIEL_GUI_COLS - from);
}

static void clear(void)
{
    first = top = scrollback = x = y = 0;
    anchor = -1;
    for (unsigned i = 0; i < ROWS; i++)
        erase(i, 0);
}

static void resize(unsigned w, unsigned h)
{
    if (!w || !h)
        return;
    cols = w > CIEL_GUI_COLS ? CIEL_GUI_COLS : w;
    rows = h > CIEL_GUI_ROWS ? CIEL_GUI_ROWS : h;
    if (y >= top + rows)
        top = y + 1 - rows;
    if (top + rows > ROWS)
        top = ROWS - rows;
    if (x >= cols)
        x = cols - 1;
    scrollback = 0;
    anchor = -1;
    ciel_tty(master, CIEL_TTY_RESIZE, (rows << 16) | cols);
}

static void newline(void)
{
    x = 0;
    if (++y < top + rows)
        return;
    if (y == ROWS) {
        first = (first + 1) % ROWS;
        y--;
    } else
        top++;
    erase(y, 0);
}

static void sgr(unsigned v)
{
    if (!v)
        color = 7;
    else if (v == 1)
        color |= 8;
    else if (v == 39)
        color = (color & 240) | 7;
    else if (v == 49)
        color &= 15;
    else if (v >= 30 && v <= 37)
        color = (color & 248) | (v - 30);
    else if (v >= 90 && v <= 97)
        color = (color & 240) | (v - 90 + 8);
    else if (v >= 40 && v <= 47)
        color = (color & 15) | ((v - 40) << 4);
}

static void display(unsigned char c)
{
    static unsigned esc, value, param;
    if (c == 27) {
        esc = 1;
        value = param = 0;
        return;
    }
    if (esc == 1) {
        esc = c == '[' ? 2 : 0;
        return;
    }
    if (esc == 2) {
        if (c >= '0' && c <= '9') {
            if (value < 1000)
                value = value * 10 + c - '0';
            return;
        }
        if (c == ';') {
            param = value;
            value = 0;
            return;
        }
        esc = 0;
        unsigned n = value ? value : 1;
        if (c == 'm') {
            if (param)
                sgr(param);
            sgr(value);
        }
        if (c == 'J' && value == 2)
            clear();
        if (c == 'K')
            erase(y, value == 2 ? 0 : x);
        if (c == 'H' || c == 'f') {
            y = top + (param && param <= rows ? param - 1 : 0);
            x = param && n <= cols ? n - 1 : 0;
        }
        if (c == 'D')
            while (n--) {
                if (x)
                    x--;
                else if (y > top) {
                    y--;
                    x = cols - 1;
                }
            }
        if (c == 'C')
            x = x + n >= cols ? cols - 1 : x + n;
        if (c == 'A')
            y = y - top < n ? top : y - n;
        if (c == 'B')
            y = y + n >= top + rows ? top + rows - 1 : y + n;
        return;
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
        newline();
    row(y)->ch[x] = c;
    row(y)->color[x++] = color;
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
            bool cursor = !scrollback && line == y && i == (x == cols ? x - 1 : x);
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
        unsigned bytes = ciel_utf8_encode((uint8_t)row(top - scrollback + i / cols)->ch[i % cols], encoded);
        if (bytes > sizeof(buf) - n)
            break;
        memcpy(buf+n, encoded, bytes);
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
    clear();
    resize(area.width / 8, area.height / 16);
    bool execute = argc == 3 && !strcmp(argv[1], "-e");
    ciel_utf8_stream_t stream = {0};
    const char *args[] = {"/system/bin/shell.elf", "-i", execute ? argv[2] : NULL};
    ciel_spawn_io_t io = {{pair[1], pair[1], pair[1]}, -1};
    char cwd[CIEL_PATH_MAX];
    if (!ciel_path(CIEL_PATH_CWD, NULL, cwd, sizeof(cwd)) && !strcmp(cwd, "/") &&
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
                if (e.code & 2)
                    key((ciel_gui_event_t){.ch = 'v', .mods = CIEL_MOD_CTRL});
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
                    display(cells[j] < 128 || (cells[j] >= 160 && cells[j] <= 255) ? cells[j] : '?');
            }
        if (!n || sources[2].ready)
            break;
        present();
    }
    ciel_close(master);
    ciel_wait(pid, NULL);
    return 0;
}
