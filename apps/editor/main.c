#include <ciel/string.h>
#include <ciel/widgets.h>

#include "buffer.h"

static ciel_widget_view_t ui;
static char path[CIEL_PATH_MAX];
static unsigned top_line;
static int modified, dragging, confirm_new;
static char message[64];
static int source = -1;
static int watch = -1;
static bool readonly, stale;
static uint64_t offset, file_size;

static void watch_document(const char *name)
{
    if (watch >= 0)
        ciel_close(watch);
    char dir[CIEL_PATH_MAX];
    ciel_strlcpy(dir, name, sizeof(dir));
    unsigned end = strlen(dir);
    while (end > 1 && dir[end - 1] != '/')
        end--;
    dir[end > 1 ? end - 1 : 1] = 0;
    watch = ciel_watch(dir);
    stale = false;
}

static void changed(void)
{
    modified = 1;
    confirm_new = 0;
    message[0] = '\0';
}

static unsigned selection_start(void)
{
    return cursor < anchor ? cursor : anchor;
}

static unsigned selection_end(void)
{
    return cursor > anchor ? cursor : anchor;
}

static void insert_text(const char *text, unsigned size)
{
    if (readonly)
        return;
    unsigned start = selection_start();
    if (!edit(start, selection_end() - start, text, size)) {
        ciel_strlcpy(message, "Document or memory limit reached", sizeof(message));
        return;
    }
    changed();
}

static bool copy_selection(void)
{
    unsigned start = selection_start(), size = selection_end() - start;
    move_gap(length);
    if (size && ciel_clipboard_set(document + start, size,
                                    CIEL_CLIPBOARD_TEXT) < 0) {
        ciel_strlcpy(message, "Clipboard unavailable or selection too large", sizeof(message));
        return false;
    }
    return true;
}

static bool unused_path(const char *stem, char candidate[CIEL_PATH_MAX])
{
    char name[11];
    for (unsigned number = 1; number < 99; number++) {
        if (ciel_path(CIEL_PATH_DOCUMENTS, stem, candidate, CIEL_PATH_MAX) < 0 ||
            strlen(candidate) + 7 > CIEL_PATH_MAX)
            break;
        if (number > 1) {
            ciel_u32(name, number);
            ciel_strlcpy(candidate + strlen(candidate), name,
                          CIEL_PATH_MAX - strlen(candidate));
        }
        ciel_strlcpy(candidate + strlen(candidate), ".txt",
                      CIEL_PATH_MAX - strlen(candidate));
        ciel_dirent_t entry;
        if (strcmp(candidate, path) && ciel_stat(candidate, &entry) == CIEL_ERR_NOT_FOUND)
            return true;
    }
    ciel_strlcpy(message, "No available new filename", sizeof(message));
    return false;
}

static void new_document(void)
{
    if (modified && !confirm_new) {
        confirm_new = 1;
        ciel_strlcpy(message, "Unsaved: New again to discard",
                      sizeof(message));
        return;
    }
    char candidate[CIEL_PATH_MAX];
    if (!unused_path("untitled", candidate))
        return;
    watch_document(candidate);
    ciel_strlcpy(path, candidate, sizeof(path));
    length = cursor = anchor = top_line = 0;
    if (source >= 0)
        ciel_close(source);
    source = -1;
    readonly = false;
    gap_at = applied = recorded = 0;
    modified = 0;
    confirm_new = 0;
    message[0] = '\0';
}

static unsigned line_start(unsigned position)
{
    while (position && byte_at(position - 1) != '\n')
        position--;
    return position;
}

static unsigned line_end(unsigned position)
{
    while (position < length && byte_at(position) != '\n')
        position++;
    return position;
}

static void move_vertical(int down)
{
    unsigned start = line_start(cursor);
    unsigned column = cursor - start;
    unsigned next;
    if (down) {
        next = line_end(cursor);
        if (next == length)
            return;
        next++;
    } else {
        if (!start)
            return;
        next = line_start(start - 1);
    }
    unsigned end = line_end(next);
    cursor = next + (column < end - next ? column : end - next);
}

static const ciel_tool_t tools[] = {
    {"Save", "save"}, {"New", "new"}, {"Undo", "undo"}, {"Redo", "redo"},
    {"Cut", "cut"}, {"Copy", "copy"}, {"Paste", "paste"}
};
enum { TOOL_COUNT = sizeof(tools) / sizeof(tools[0]) };
static ciel_draw_command_t commands[TOOL_COUNT];
static ciel_display_list_t toolbar = {commands, 0, TOOL_COUNT};

static void append(char *target, size_t cap, const char *part)
{
    size_t used = strlen(target);
    if (used < cap)
        ciel_strlcpy(target + used, part, cap - used);
}

/* Compute document positions once per frame, not once per 64x64 tile. */
static unsigned cursor_line, cursor_x, total_lines;
static unsigned starts[CIEL_GUI_SURFACE_MAX_HEIGHT / 16 + 1], visible_count;
static bool follow;

static void prepare(ciel_widget_view_t *v, void *context)
{
    (void)context;
    static unsigned toolbar_width;
    if (toolbar_width != v->width) {
        toolbar_width = v->width;
        ciel_toolbar_layout(&toolbar, tools, TOOL_COUNT, toolbar_width, toolbar_width < 424);
    }
    unsigned old_top = top_line, old_line = cursor_line;
    cursor_line = 0;
    cursor_x = cursor - line_start(cursor);
    total_lines = 1;
    for (unsigned i = 0; i < length; i++)
        if (byte_at(i) == '\n') {
            total_lines++;
            if (i < cursor)
                cursor_line++;
        }
    unsigned visible = v->height > 66 ? (v->height - 66) / 16 : 1;
    if (follow && cursor_line < top_line)
        top_line = cursor_line;
    else if (follow && cursor_line >= top_line + visible)
        top_line = cursor_line - visible + 1;
    follow = false;
    if (top_line >= total_lines)
        top_line = total_lines - 1;
    unsigned at = 0;
    for (unsigned i = 0; i < top_line; i++)
        at = line_end(at) + 1;
    visible_count = 0;
    while (visible_count < visible && at <= length) {
        starts[visible_count++] = at;
        at = line_end(at) + 1;
    }
    starts[visible_count] = at;
    if (!v->dirty) {
        if (top_line != old_top)
            ciel_widget_invalidate(v, 0, 28, v->width, v->height - 28);
        else {
            if (old_line >= top_line && old_line - top_line < visible_count)
                ciel_widget_invalidate(v, 0, 36 + (old_line - top_line) * 16, v->width, 16);
            if (cursor_line >= top_line && cursor_line - top_line < visible_count)
                ciel_widget_invalidate(v, 0, 36 + (cursor_line - top_line) * 16, v->width, 16);
        }
    }
}

static void paint(ciel_widget_view_t *view, ciel_canvas_t *canvas,
                  void *context)
{
    (void)context;
    const ciel_gui_theme_t *theme = &view->theme;
    int w = (int)view->width, h = (int)view->height;
    ciel_canvas_fill(canvas, 0, 0, w, h, 0xf0eff4u);
    ciel_canvas_fill(canvas, 0, 0, w, 28, theme->panel);
    ciel_canvas_fill(canvas, 0, 27, w, 1, theme->border);
    if (canvas->ty < 28)
        ciel_canvas_replay(canvas, &toolbar);
    unsigned columns = w > 16 ? (w - 16) / 8 : 1;
    char line[96];
    for (unsigned y = 0; y < visible_count; y++) {
        int py = 36 + (int)y * 16;
        if (py >= canvas->ty + canvas->height || py + 16 <= canvas->ty)
            continue;
        unsigned start = starts[y], end = starts[y + 1] - 1;
        if (anchor != cursor) {
            unsigned lo = selection_start(), hi = selection_end();
            if (lo < end && hi > start) {
                unsigned a = lo > start ? lo - start : 0;
                unsigned b = hi < end ? hi - start : end - start;
                if (b > columns) b = columns;
                if (a < b)
                    ciel_canvas_fill(canvas, 8 + a * 8,
                                      36 + (int)y * 16, (b - a) * 8,
                                      16, theme->selection);
            }
        }
        unsigned n = end - start;
        if (n > columns)
            n = columns;
        if (n >= sizeof(line))
            n = sizeof(line) - 1;
        unsigned shift = cursor >= start && cursor <= end && cursor - start >= columns && n ?
                         cursor - start - n + 1 : 0;
        if (n > end - start - shift)
            n = end - start - shift;
        for (unsigned x = 0; x < n; x++) {
            char c = byte_at(start + shift + x);
            line[x] = c >= 32 && c < 127 ? c : ' ';
        }
        line[n] = '\0';
        ciel_canvas_text(canvas, 8, 36 + (int)y * 16, w - 16,
                          line, theme->foreground);
    }
    if (cursor_line >= top_line && cursor_line < top_line + visible_count &&
        columns)
        ciel_canvas_fill(canvas, 8 + (int)(cursor_x < columns ? cursor_x : columns - 1) * 8,
                          36 + (int)(cursor_line - top_line) * 16,
                          2, 16, theme->accent_light);

    if (canvas->ty + canvas->height <= h - 22)
        return;
    ciel_canvas_fill(canvas, 0, h - 22, w, 22, theme->panel);
    ciel_canvas_fill(canvas, 0, h - 22, w, 1, theme->border);
    char status[320] = "";
    char number[11];
    append(status, sizeof(status), modified ? "*" : " ");
    append(status, sizeof(status), path);
    append(status, sizeof(status), "  line ");
    ciel_u32(number, cursor_line + 1);
    append(status, sizeof(status), number);
    append(status, sizeof(status), "/");
    ciel_u32(number, total_lines);
    append(status, sizeof(status), number);
    append(status, sizeof(status), "  col ");
    ciel_u32(number, cursor_x + 1);
    append(status, sizeof(status), number);
    append(status, sizeof(status), "  ");
    ciel_u32(number, length);
    append(status, sizeof(status), number);
    append(status, sizeof(status), " bytes");
    if (readonly && !message[0])
        ciel_canvas_text(canvas, 6, h - 19, w - 12,
                         "Read only: large file. PgUp/PgDn: previous/next", theme->danger);
    else if (message[0])
        ciel_canvas_text(canvas, 6, h - 19, w - 12, message, theme->danger);
    else if (stale)
        ciel_canvas_text(canvas, 6, h - 19, w - 12,
                         "File changed on disk. Ctrl+Shift+S: save a copy", theme->danger);
    else {
        ciel_canvas_text(canvas, 6, h - 19, w - 116, status, theme->muted);
        ciel_canvas_text(canvas, w - 104, h - 19, 100,
                          "Ctrl+S save", theme->muted);
    }
}

static void render(void)
{
    follow = true;
    ui.dirty = true;
    ciel_widget_flush(&ui);
}

static void save(bool copy)
{
    if (readonly || (!copy && !modified && source >= 0))
        return;
    char candidate[CIEL_PATH_MAX];
    if (copy && !unused_path("copy", candidate))
        return;
    move_gap(length);
    int result = ciel_replace_file(copy ? candidate : path, copy ? -1 : source, document, length);
    if (result) {
        if (!copy && (result == CIEL_ERR_BUSY || result == CIEL_ERR_EXISTS)) {
            stale = true;
            message[0] = 0;
        } else
            ciel_strlcpy(message, ciel_strerror(result), sizeof(message));
        return;
    }
    if (copy) {
        if (source >= 0)
            ciel_close(source);
        source = -1;
        ciel_strlcpy(path, candidate, sizeof(path));
        watch_document(path);
    }
    if (source < 0)
        source = ciel_open(path);
    stale = false;
    modified = confirm_new = 0;
    message[0] = 0;
    if (source < 0) {
        readonly = true;
        ciel_strlcpy(message, "Saved but cannot reopen: read only", sizeof(message));
    }
}

static void toolbar_action(unsigned action)
{
    if (readonly && action != 1 && action != 5)
        return;
    if (action == 0)
        save(false);
    else if (action == 1)
        new_document();
    else if (action == 2 || action == 3) {
        if (replay(action == 3))
            changed();
    }
    else if (action == 4 || action == 5) {
        if (copy_selection() && action == 4 && cursor != anchor)
            insert_text("", 0);
    } else if (action == 6) {
        char text[CIEL_CLIPBOARD_MAX];
        unsigned kind;
        int size = ciel_clipboard_get(text, sizeof(text), &kind);
        if (size > 0 && kind == CIEL_CLIPBOARD_TEXT)
            insert_text(text, (unsigned)size);
    }
    render();
}

static unsigned position_at(int x, int y)
{
    unsigned row = y > 36 ? (unsigned)(y - 36) / 16 : 0;
    unsigned line = top_line + row, offset = 0;
    while (line-- && offset < length) {
        offset = line_end(offset);
        if (offset < length)
            offset++;
    }
    unsigned end = line_end(offset);
    unsigned column = x > 8 ? (unsigned)(x - 8) / 8 : 0;
    return offset + (column < end - offset ? column : end - offset);
}

static void load_page(uint64_t start)
{
    unsigned want = file_size - start > 4096 ? 4096 : (unsigned)(file_size - start);
    if (!readonly)
        want = (unsigned)file_size;
    length = gap_at = cursor = anchor = top_line = 0;
    offset = start;
    message[0] = 0;
    if (ciel_seek(source, start) < 0)
        goto incomplete;
    while (length < want) {
        int n = ciel_read(source, document + length, want - length);
        if (n <= 0)
            goto incomplete;
        length += n;
    }
    char extra;
    if (!readonly && ciel_read(source, &extra, 1) != 0)
        goto incomplete;
    gap_at = length;
    return;
incomplete:
    gap_at = length;
    readonly = true;
    ciel_strlcpy(message, "Incomplete read: saving disabled", sizeof(message));
}

int main(int argc, char **argv)
{
    if (ciel_path(argc > 1 ? CIEL_PATH_CWD : CIEL_PATH_DOCUMENTS,
                  argc > 1 ? argv[1] : "note.txt", path, sizeof(path)) < 0)
        return 1;
    watch_document(path);
    source = ciel_open(path);
    if (source == CIEL_ERR_NOT_FOUND)
        source = -1;
    else {
        ciel_dirent_t info;
        if (source < 0 || ciel_stat(path, &info) != 1) {
            readonly = true;
            ciel_strlcpy(message, "Cannot open document: saving disabled", sizeof(message));
        } else {
            file_size = info.size;
            readonly = file_size > CIEL_ARENA_MAX || !reserve((unsigned)file_size);
            if (readonly && !reserve(4096))
                return 1;
            load_page(0);
        }
    }
    bool roomy = ciel_widget_roomy();
    if (ciel_widget_open(&ui, "Text Editor",
                          roomy ? 660 : 500, roomy ? 400 : 320) < 0)
        return 1;
    ui.on_prepare = prepare;
    ui.on_paint = paint;
    render();
    ciel_gui_event_t event;
    for (;;) {
        unsigned ready;
        int next = ciel_widget_next(&ui, watch, &ready, &event);
        if (next < 0)
            break;
        if (ready) {
            ciel_file_event_t change;
            if (ciel_read(watch, &change, sizeof(change)) <= 0) {
                ciel_close(watch);
                watch = -1;
            }
            /* A save also queues events. Compare the open version instead
             * of guessing from the filename or discarding queued writes. */
            bool conflict = watch < 0 || ciel_file_current(path, source) != 1;
            if (stale != conflict) {
                stale = conflict;
                render();
            }
        }
        if (!next)
            continue;
        if (event.type == CIEL_GUI_CLOSE)
            break;
        if (event.type == CIEL_GUI_RESIZE) {
            render();
            continue;
        }
        if (event.type == CIEL_GUI_MOUSE && (event.code & 1) &&
            event.y >= 3 && event.y < 25 && event.x >= 4) {
            int tool = ciel_toolbar_at(&toolbar, event.x, event.y);
            if (tool >= 0)
                toolbar_action(tool);
            continue;
        }
        if (event.type == CIEL_GUI_MOUSE &&
            !event.ch && event.y >= 28 && event.y < (int)ui.height - 22) {
            if (event.code & CIEL_GUI_MOUSE_LEFT) {
                cursor = anchor = position_at(event.x, event.y);
                dragging = 1;
                render();
            } else if (dragging && (event.mods & CIEL_GUI_MOUSE_LEFT)) {
                cursor = position_at(event.x, event.y);
                render();
            } else if (event.mods >> 8 & CIEL_GUI_MOUSE_LEFT) {
                dragging = 0;
                cursor = position_at(event.x, event.y);
                render();
            }
            continue;
        }
        if (event.type == CIEL_GUI_MOUSE && (int32_t)event.ch) {
            int step = (int32_t)event.ch > 0 ? -3 : 3;
            int next = (int)top_line + step;
            top_line = next > 0 ? (unsigned)next : 0;
            ui.dirty = true;
            ciel_widget_flush(&ui);
            continue;
        }
        if (event.type != CIEL_GUI_KEY)
            continue;
        if (event.code == CIEL_KEY_ESCAPE)
            break;
        bool local = cursor == anchor && !(event.mods & (CIEL_MOD_CTRL | CIEL_MOD_SHIFT)) &&
                     ((event.ch >= 32 && event.ch < 127) || event.code == CIEL_KEY_TAB ||
                      event.code == CIEL_KEY_LEFT || event.code == CIEL_KEY_RIGHT ||
                      event.code == CIEL_KEY_UP || event.code == CIEL_KEY_DOWN ||
                      event.code == CIEL_KEY_HOME || event.code == CIEL_KEY_END);
        if (readonly && source >= 0 && event.code == CIEL_KEY_PAGEDOWN &&
            offset + 4096 < file_size) {
            load_page(offset + 4096);
        } else if (readonly && event.code == CIEL_KEY_PAGEUP && offset) {
            load_page(offset - 4096);
        } else if (event.mods & CIEL_MOD_CTRL) {
            char key = event.ch >= 'A' && event.ch <= 'Z' ?
                       (char)(event.ch - 'A' + 'a') : (char)event.ch;
            if (key == 'a') {
                anchor = 0;
                cursor = length;
            } else if (key == 's') {
                save(event.mods & CIEL_MOD_SHIFT);
            } else if (key == 'n') {
                new_document();
            } else if (key == 'z') {
                toolbar_action(2);
            } else if (key == 'y') {
                toolbar_action(3);
            } else if (key == 'c') {
                toolbar_action(5);
            } else if (key == 'x') {
                toolbar_action(4);
            } else if (key == 'v') {
                toolbar_action(6);
            }
        } else if (event.code == CIEL_KEY_LEFT && cursor) {
            cursor--;
        } else if (event.code == CIEL_KEY_RIGHT && cursor < length) {
            cursor++;
        } else if (event.code == CIEL_KEY_UP) {
            move_vertical(0);
        } else if (event.code == CIEL_KEY_DOWN) {
            move_vertical(1);
        } else if (event.code == CIEL_KEY_PAGEUP ||
                   event.code == CIEL_KEY_PAGEDOWN) {
            unsigned rows = ui.height > 66 ?
                            (ui.height - 66) / 16 : 1;
            for (unsigned i = 0; i < rows; i++)
                move_vertical(event.code == CIEL_KEY_PAGEDOWN);
        } else if (event.code == CIEL_KEY_HOME) {
            cursor = line_start(cursor);
        } else if (event.code == CIEL_KEY_END) {
            cursor = line_end(cursor);
        } else if (event.code == CIEL_KEY_BACKSPACE ||
                   event.code == CIEL_KEY_DELETE) {
            if (!readonly && cursor == anchor) {
                if (event.code == CIEL_KEY_BACKSPACE && cursor)
                    anchor--;
                if (event.code == CIEL_KEY_DELETE && cursor < length)
                    anchor++;
            }
            if (cursor != anchor)
                insert_text("", 0);
        } else if (event.code == CIEL_KEY_ENTER ||
                   (event.ch >= 32 && event.ch < 127)) {
            char ch = event.code == CIEL_KEY_ENTER ? '\n' : (char)event.ch;
            insert_text(&ch, 1);
        } else if (event.code == CIEL_KEY_TAB) {
            insert_text("    ", 4);
        }
        if (!(event.mods & CIEL_MOD_SHIFT) &&
            !(event.mods & CIEL_MOD_CTRL))
            anchor = cursor;
        if (local) {
            follow = true;
            ui.dirty_footer = 22;
            ciel_widget_flush(&ui);
        } else
            render();
    }
    ciel_widget_close(&ui);
    return 0;
}
