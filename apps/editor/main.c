#include <ciel/file_dialog.h>
#include <ciel/string.h>
#include <ciel/text.h>
#include <ciel/widgets.h>

#include "buffer.h"

static ciel_widget_view_t ui;
static char path[CIEL_PATH_MAX];
static unsigned top_line;
static bool modified, dragging, closing;
static char message[64];
static int source = -1;
static int watch = -1;
static bool readonly, stale;
static uint64_t offset, file_size;
static ciel_file_portal_t picker;
static char target[CIEL_PATH_MAX];
static int replacement = -1;
enum { EDITING, PICKING, DISCARD, OVERWRITE };
enum { NEW = 1, OPEN, SAVE, SAVE_AS, UNDO, REDO, CUT, COPY, PASTE, FIND, SELECT_ALL,
       CLOSE, NEXT_MATCH, NUMBERS, SUBSTITUTE, GO_LINE };
enum { BAR = CIEL_MENU_HEIGHT, DOC = BAR + 60, FOOT = 22 };
static unsigned mode, pending;
static bool numbers = true, second_field, crlf;
static unsigned finding;
static char query[96], substitute[96], line_number[10];
static ciel_input_edit_t search, replace_input;

#define ITEM(label, id) {label, id, false, false}
static const ciel_menu_item_t files[] = {
    ITEM("New          Ctrl+N", NEW), ITEM("Open...      Ctrl+O", OPEN),
    ITEM("Save         Ctrl+S", SAVE), ITEM("Save as...   Ctrl+Shift+S", SAVE_AS),
    ITEM("Close        Alt+F4", CLOSE)
};
static const ciel_menu_item_t editing[] = {
    ITEM("Undo         Ctrl+Z", UNDO), ITEM("Redo         Ctrl+Y", REDO),
    ITEM("Cut          Ctrl+X", CUT), ITEM("Copy         Ctrl+C", COPY),
    ITEM("Paste        Ctrl+V", PASTE), ITEM("Select all   Ctrl+A", SELECT_ALL)
};
static const ciel_menu_item_t searching[] = {
    ITEM("Find...      Ctrl+F", FIND), ITEM("Find next    Ctrl+G", NEXT_MATCH),
    ITEM("Replace...   Ctrl+H", SUBSTITUTE), ITEM("Go to line   Ctrl+L", GO_LINE)
};
static ciel_menu_item_t options[] = {ITEM("Line numbers", NUMBERS)};
static const ciel_menu_t menus[] = {
    CIEL_MENU("File", files), CIEL_MENU("Edit", editing),
    CIEL_MENU("Search", searching), CIEL_MENU("View", options)
};
#undef ITEM

static const char *document_name(void)
{
    const char *name = *path ? path : "Untitled";
    for (const char *p = path; *p; p++)
        if (*p == '/')
            name = p+1;
    return name;
}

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

static void switch_document(const char *name, int fd)
{
    if (source >= 0)
        ciel_close(source);
    source = fd;
    ciel_strlcpy(path, name, sizeof(path));
    if (*path)
        watch_document(path);
    else {
        if (watch >= 0)
            ciel_close(watch);
        watch = -1;
        stale = false;
    }
    finding = false;
    crlf = false;
    applied = recorded = 0;
    modified = readonly = false;
    length = gap_at = cursor = anchor = top_line = 0;
    file_size = offset = 0;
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

/* The gap can fall inside a sequence after a byte-preserving paste or undo. */
static unsigned next_cell(unsigned at)
{
    if (at >= length)
        return length;
    if (byte_at(at) == '\r' && at + 1 < length && byte_at(at + 1) == '\n')
        return at + 2;
    if ((uint8_t)byte_at(at) < 128)
        return at + 1;
    char bytes[4];
    unsigned n = length - at < 4 ? length - at : 4;
    for (unsigned i = 0; i < n; i++)
        bytes[i] = byte_at(at + i);
    uint32_t ch;
    return at + ciel_utf8_decode(bytes, n, &ch);
}

static unsigned previous_cell(unsigned at)
{
    if (at >= 2 && byte_at(at-1) == '\n' && byte_at(at-2) == '\r')
        return at - 2;
    char bytes[4];
    unsigned n = at < 4 ? at : 4;
    for (unsigned i = 0; i < n; i++)
        bytes[i] = byte_at(at - n + i);
    return at - n + ciel_utf8_prev(bytes, n);
}

static unsigned cell_count(unsigned at, unsigned end)
{
    unsigned count = 0;
    for (; at < end; at = next_cell(at))
        count++;
    return count;
}

static unsigned cell_at(unsigned at, unsigned end, unsigned column)
{
    if (end > at && end < length && byte_at(end) == '\n' && byte_at(end - 1) == '\r')
        end--;
    while (column-- && at < end)
        at = next_cell(at);
    return at;
}

static void move_vertical(int down)
{
    unsigned start = line_start(cursor);
    unsigned column = cell_count(start, cursor);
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
    cursor = cell_at(next, end, column);
}

static const ciel_tool_t tools[] = {
    {"New", "new"}, {"Open", "folder"}, {"Save", "save"}, {"Save as", "rename"},
    {NULL, "undo"}, {NULL, "redo"}, {NULL, "cut"}, {NULL, "copy"}, {NULL, "paste"},
    {"Find", "search"}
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

static int margin(void)
{
    return numbers && ui.width >= 216 ? (total_lines >= 10000 ? 66 : 50) : 10;
}

static unsigned columns_visible(void)
{
    int width = (int)ui.width - margin() - 10;
    return width >= 8 ? (unsigned)width / 8 : 1;
}

static unsigned rows_visible(void)
{
    return ui.height >= DOC + FOOT + 16 ? (ui.height - DOC - FOOT) / 16 : 1;
}

static ciel_box_t search_box(void)
{
    int width = ui.width > 170 ? (int)ui.width - 146 : 42;
    if (finding == SUBSTITUTE)
        width = (width - 14) / 2;
    return (ciel_box_t){8, BAR+3, width, 24};
}

static ciel_box_t replacement_box(void)
{
    ciel_box_t box = search_box();
    box.x += box.width + 14;
    return box;
}

static bool matches_at(unsigned at, unsigned n)
{
    if (!n || n > length - at)
        return false;
    for (unsigned i = 0; i < n; i++)
        if (byte_at(at + i) != query[i])
            return false;
    return true;
}

static void find_match(bool backwards)
{
    unsigned n = strlen(query);
    if (!n)
        return;
    unsigned at = backwards ? selection_start() : selection_end();
    for (unsigned tries = 0; tries < length; tries++) {
        if (backwards)
            at = at ? at-1 : length-1;
        else if (at == length)
            at = 0;
        if (matches_at(at, n)) {
            anchor = at;
            cursor = at + n;
            message[0] = 0;
            follow = true;
            return;
        }
        if (!backwards)
            at++;
    }
    ciel_strlcpy(message, "No match in this document", sizeof(message));
}

static void replace_matches(bool all)
{
    unsigned n = strlen(query), size = strlen(substitute);
    if (readonly || !n)
        return;
    if (!all) {
        if (selection_end() - selection_start() != n || !matches_at(selection_start(), n))
            find_match(false);
        if (selection_end() - selection_start() == n && matches_at(selection_start(), n))
            insert_text(substitute, size);
        return;
    }
    unsigned count = 0;
    for (unsigned i = 0; i < length;) {
        if (matches_at(i, n)) {
            count++;
            i += n;
        } else
            i++;
    }
    if (!count) {
        ciel_strlcpy(message, "No match in this document", sizeof(message));
        return;
    }
    /* Reserve once so a growing replacement cannot fail halfway through. */
    if (!reserve(length - count * n + count * size)) {
        ciel_strlcpy(message, "Document or memory limit reached", sizeof(message));
        return;
    }
    for (unsigned i = 0; i < length;) {
        if (matches_at(i, n)) {
            edit(i, n, substitute, size);
            i += size;
        } else
            i++;
    }
    changed();
    ciel_u32(message, count);
    append(message, sizeof(message), " replacements");
}

static void go_line(void)
{
    unsigned number = 0;
    for (const char *s = line_number; *s; s++) {
        if (*s < '0' || *s > '9' || number > total_lines) {
            number = 0;
            break;
        }
        number = number * 10 + *s - '0';
    }
    if (!number || number > total_lines) {
        ciel_strlcpy(message, "Line outside document", sizeof(message));
        return;
    }
    cursor = 0;
    while (--number)
        cursor = line_end(cursor) + 1;
    anchor = cursor;
    finding = 0;
    message[0] = 0;
}

static void prepare(ciel_widget_view_t *v, void *context)
{
    (void)context;
    static unsigned toolbar_width, previous_height;
    if (toolbar_width != v->width) {
        toolbar_width = v->width;
        ciel_toolbar_layout(&toolbar, tools, TOOL_COUNT, toolbar_width, toolbar_width < 480);
        for (unsigned i = 0; i < toolbar.count; i++)
            commands[i].y += BAR;
    }
    if (mode != EDITING && previous_height == v->height)
        return;
    previous_height = v->height;
    unsigned old_top = top_line, old_line = cursor_line;
    cursor_line = 0;
    cursor_x = cell_count(line_start(cursor), cursor);
    total_lines = 1;
    for (unsigned i = 0; i < length; i++)
        if (byte_at(i) == '\n') {
            total_lines++;
            if (i < cursor)
                cursor_line++;
        }
    unsigned visible = rows_visible();
    if (follow && cursor_line < top_line)
        top_line = cursor_line;
    else if (follow && cursor_line >= top_line + visible)
        top_line = cursor_line - visible + 1;
    follow = false;
    unsigned last = total_lines > visible ? total_lines - visible : 0;
    if (top_line > last)
        top_line = last;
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
            ciel_widget_invalidate(v, 0, DOC, v->width, v->height - DOC);
        else {
            if (old_line >= top_line && old_line - top_line < visible_count)
                ciel_widget_invalidate(v, 0, DOC + (old_line - top_line) * 16, v->width, 16);
            if (cursor_line >= top_line && cursor_line - top_line < visible_count)
                ciel_widget_invalidate(v, 0, DOC + (cursor_line - top_line) * 16, v->width, 16);
        }
    }
}

/* Paint, highlight and hit-test the same slice of a long active line. */
static unsigned first_column(unsigned line, unsigned columns)
{
    return line == cursor_line && cursor_x >= columns ? cursor_x - columns + 1 : 0;
}

static void paint_document(ciel_widget_view_t *view, ciel_canvas_t *canvas)
{
    const ciel_gui_theme_t *theme = &view->theme;
    int w = (int)view->width, h = (int)view->height;
    int x0 = margin();
    ciel_canvas_fill(canvas, 0, 0, w, h, theme->surface);
    ciel_canvas_gradient(canvas, 0, BAR, w, 30, theme->panel_light, theme->panel);
    if (canvas->ty < DOC) {
        if (finding) {
            ciel_canvas_input(canvas, search_box(), finding == GO_LINE ? line_number : query,
                              &search, !second_field);
            if (finding == SUBSTITUTE) {
                ciel_canvas_text(canvas, replacement_box().x-11, BAR+7, 8, ">", theme->muted);
                ciel_canvas_input(canvas, replacement_box(), substitute, &replace_input, second_field);
            }
            if (finding != GO_LINE)
                ciel_canvas_button(canvas, w-132, BAR+3, 48, 24, finding == FIND ? "Prev" : "All", false);
            ciel_canvas_button(canvas, w-80, BAR+3, 48, 24,
                               finding == FIND ? "Next" : finding == GO_LINE ? "Go" : "Once", true);
            ciel_canvas_button(canvas, w-28, BAR+3, 24, 24, "X", false);
        } else
            ciel_canvas_replay(canvas, &toolbar);
        ciel_canvas_fill(canvas, 0, BAR+30, w, 26, theme->panel);
        ciel_canvas_fill(canvas, 0, BAR+30, w, 1, theme->border);
        ciel_canvas_icon(canvas, "editor", 9, BAR+35, 16);
        ciel_canvas_text(canvas, 32, BAR+35, w-126, document_name(), theme->foreground);
        ciel_canvas_text(canvas, w-84, BAR+35, 80, readonly ? "Read only" :
                         modified ? "Modified" : source < 0 ? "New file" : "Saved",
                         modified ? theme->accent : theme->muted);
        ciel_canvas_fill(canvas, 0, BAR+55, w, 1, theme->border);
    }
    unsigned columns = columns_visible();
    if (x0 > 10) {
        ciel_canvas_fill(canvas, 0, DOC-4, x0-6, h-DOC, theme->panel_light);
        ciel_canvas_fill(canvas, x0-6, DOC-4, 1, h-DOC, theme->border);
    }
    char line[CIEL_GUI_SURFACE_MAX_WIDTH / 2 + 1];
    for (unsigned y = 0; y < visible_count; y++) {
        int py = DOC + (int)y * 16;
        if (py >= canvas->ty + canvas->height || py + 16 <= canvas->ty)
            continue;
        unsigned end = starts[y + 1] - 1;
        unsigned start = cell_at(starts[y], end, first_column(top_line + y, columns));
        if (end > start && end < length && byte_at(end - 1) == '\r')
            end--;
        bool current = cursor_line == top_line + y;
        if (current) {
            ciel_canvas_fill(canvas, x0-5, py, w-x0, 16, theme->panel_light);
            ciel_canvas_fill(canvas, 0, py, 3, 16, theme->accent);
        }
        if (x0 > 10) {
            char number[11];
            ciel_u32(number, top_line + y + 1);
            ciel_canvas_text(canvas, x0-12-(int)strlen(number)*8, py, x0-10, number,
                             current ? theme->accent : theme->muted);
        }
        unsigned stop = cell_at(start, end, columns);
        for (unsigned at = start; at < stop; at++) {
            uint8_t ch = byte_at(at);
            line[at - start] = ch < 32 ? ' ' : ch;
        }
        line[stop - start] = 0;
        unsigned first = selection_start() > start ? selection_start() : start;
        unsigned last = selection_end() < stop ? selection_end() : stop;
        ciel_canvas_text(canvas, x0, py, w - x0 - 8, line, theme->foreground);
        if (first < last) {
            int x = x0 + ciel_utf8_cells(line, first - start) * 8;
            int width = ciel_utf8_cells(line + (first - start), last - first) * 8;
            ciel_canvas_fill(canvas, x, py, width, 16, theme->selection);
            ciel_canvas_text(canvas, x, py, width, line + (first - start), theme->accent_text);
        }
    }
    if (cursor_line >= top_line && cursor_line < top_line + visible_count &&
        columns)
        ciel_canvas_fill(canvas, x0 + (int)(cursor_x < columns ? cursor_x : columns - 1) * 8,
                          DOC + (int)(cursor_line - top_line) * 16,
                          2, 16, theme->accent);
    if (total_lines > visible_count && h > DOC + FOOT + 16) {
        unsigned range = h - DOC - FOOT;
        unsigned thumb = 12 + (range - 12) * visible_count / total_lines;
        unsigned pos = top_line * (range - thumb) / (total_lines - visible_count);
        ciel_canvas_fill(canvas, w-7, DOC+pos, 5, thumb, theme->muted);
    }

    if (canvas->ty + canvas->height <= h - 22)
        return;
    ciel_canvas_fill(canvas, 0, h - 22, w, 22, theme->panel);
    ciel_canvas_fill(canvas, 0, h - 22, w, 1, theme->border);
    char status[320] = "";
    char number[11];
    append(status, sizeof(status), "Ln ");
    ciel_u32(number, cursor_line + 1);
    append(status, sizeof(status), number);
    append(status, sizeof(status), "/");
    ciel_u32(number, total_lines);
    append(status, sizeof(status), number);
    append(status, sizeof(status), "   Col ");
    ciel_u32(number, cursor_x + 1);
    append(status, sizeof(status), number);
    append(status, sizeof(status), "  ");
    ciel_u32(number, length);
    append(status, sizeof(status), number);
    append(status, sizeof(status), " bytes");
    if (cursor != anchor) {
        ciel_u32(number, selection_end() - selection_start());
        append(status, sizeof(status), "   ");
        append(status, sizeof(status), number);
        append(status, sizeof(status), " selected");
    }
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
                          finding == GO_LINE ? "Go to line" : finding == SUBSTITUTE ? "Tab: switch" :
                          finding ? "Enter: Next" : crlf ? "UTF-8 CRLF" : "UTF-8 LF", theme->muted);
    }
}

static ciel_dialog_t confirmation(void)
{
    int width = ui.width > 420 ? 400 : (int)ui.width - 12;
    int height = ui.height > 146 ? 134 : (int)ui.height - 8;
    bool overwrite = mode == OVERWRITE;
    return (ciel_dialog_t){{((int)ui.width - width) / 2, ((int)ui.height - height) / 2, width, height},
                           overwrite ? "Replace existing file?" : "Discard unsaved edits?",
                           overwrite ? "Replace" : "Discard", "Cancel"};
}

static void paint(ciel_widget_view_t *view, ciel_canvas_t *canvas, void *context)
{
    (void)context;
    paint_document(view, canvas);
    if (mode == DISCARD || mode == OVERWRITE) {
        ciel_dialog_t d = confirmation();
        ciel_box_t b = d.box;
        ciel_canvas_dialog(canvas, d);
        const char *name = mode == OVERWRITE ? target : document_name();
        int columns = (b.width - 28) / 8;
        int skip = (int)strlen(name) - columns;
        ciel_canvas_text(canvas, b.x + 14, b.y + (b.height > 110 ? 36 : 26), b.width - 28,
                         name + (skip > 0 ? skip : 0), canvas->theme->foreground);
        if (b.height > 120)
            ciel_canvas_text(canvas, b.x + 14, b.y + 64, b.width - 28,
                             mode == OVERWRITE ? "Ctrl+R replaces this file. Esc cancels." :
                             "Ctrl+D discards edits. Esc keeps them.", canvas->theme->danger);
    }
}

static void render(void)
{
    follow = true;
    ui.dirty = true;
    ciel_widget_flush(&ui);
}

static bool save_to(const char *name, int expected)
{
    bool same = !strcmp(path, name);
    if (readonly)
        return false;
    move_gap(length);
    int result = ciel_replace_file(name, expected, document, length);
    if (result) {
        if (same && (result == CIEL_ERR_BUSY || result == CIEL_ERR_EXISTS)) {
            stale = true;
            message[0] = 0;
        } else
            ciel_strlcpy(message, result == CIEL_ERR_BUSY ? "Target changed. Save as again." :
                         ciel_strerror(result), sizeof(message));
        return false;
    }
    if (!same) {
        if (source >= 0)
            ciel_close(source);
        source = expected;
        ciel_strlcpy(path, name, sizeof(path));
        watch_document(path);
    }
    if (source < 0)
        source = ciel_open(path);
    stale = false;
    modified = false;
    message[0] = 0;
    if (source < 0) {
        readonly = true;
        ciel_strlcpy(message, "Saved but cannot reopen: read only", sizeof(message));
    }
    return true;
}

static void open_document(const char *name, bool initial);

static void proceed(unsigned action)
{
    if (action == CLOSE)
        closing = true;
    else if (action == OPEN)
        open_document(target, false);
    else if (action == NEW)
        switch_document("", -1);
}

static void request(unsigned action)
{
    if (modified) {
        pending = action;
        mode = DISCARD;
    } else
        proceed(action);
}

static void pick_file(bool save)
{
    const char *initial = path;
    if (save && stale) {
        if (!unused_path("copy", target))
            return;
        initial = target;
    }
    if (ciel_portal_beside(&picker, save ? CIEL_FILE_SAVE : CIEL_FILE_OPEN,
                           initial, CIEL_PATH_DOCUMENTS, NULL))
        ciel_strlcpy(message, "Cannot browse folders", sizeof(message));
    else
        mode = PICKING;
}

static void modal_event(const ciel_gui_event_t *e)
{
    if (mode == PICKING) {
        int choice = ciel_portal_poll(&picker);
        if (choice == CIEL_DIALOG_WAIT)
            return;
        mode = EDITING;
        ui.dirty = true;
        if (choice == CIEL_DIALOG_CANCEL)
            return;
        if (choice < 0 || ciel_portal_result(&picker, 0, target, sizeof(target))) {
            ciel_strlcpy(message, "File dialog failed", sizeof(message));
            return;
        }
        if (picker.mode == CIEL_FILE_OPEN)
            request(OPEN);
        else if (!strcmp(target, path))
            save_to(path, source);
        else {
            /* Pin the exact version the user is about to confirm. A missing
             * destination must still be absent at the point of creation. */
            int fd = ciel_open(target);
            if (fd == CIEL_ERR_NOT_FOUND)
                save_to(target, -1);
            else if (fd < 0)
                ciel_strlcpy(message, ciel_strerror(fd), sizeof(message));
            else {
                replacement = fd;
                mode = OVERWRITE;
            }
        }
        return;
    }
    bool overwrite = mode == OVERWRITE;
    int choice = ciel_dialog_event(confirmation(), e);
    if (e->type == CIEL_GUI_KEY && (e->mods & CIEL_MOD_CTRL) &&
        (e->ch | 32u) == (overwrite ? 'r' : 'd'))
        choice = CIEL_DIALOG_ACCEPT;
    if (choice == CIEL_DIALOG_WAIT)
        return;
    ui.dirty = true;
    mode = EDITING;
    if (overwrite) {
        if (choice != CIEL_DIALOG_ACCEPT || !save_to(target, replacement))
            ciel_close(replacement);
        replacement = -1;
    } else if (choice == CIEL_DIALOG_ACCEPT)
        proceed(pending);
}

static void action(ciel_widget_view_t *view, unsigned id, void *context)
{
    (void)context;
    dragging = false;
    view->dirty = true;
    if (id == FIND || id == GO_LINE || id == SUBSTITUTE || (id == NEXT_MATCH && !*query)) {
        finding = id == NEXT_MATCH || (id == SUBSTITUTE && readonly) ? FIND : id;
        second_field = false;
        message[0] = 0;
        line_number[0] = 0;
        ciel_input_begin(&search, finding == GO_LINE ? line_number : query, true);
        ciel_input_begin(&replace_input, substitute, true);
    } else if (id == NEXT_MATCH)
        find_match(false);
    else if (id == NUMBERS)
        options[0].checked = numbers = !numbers;
    else if (id == OPEN)
        pick_file(false);
    else if (id == NEW || id == CLOSE)
        request(id);
    else if (id == SELECT_ALL) {
        anchor = 0;
        cursor = length;
    } else if (readonly && id != COPY)
        return;
    else if (id == SAVE_AS)
        pick_file(true);
    else if (id == SAVE) {
        if (!*path)
            pick_file(true);
        else if (modified || source < 0)
            save_to(path, source);
    } else if (id == UNDO || id == REDO) {
        if (replay(id == REDO))
            changed();
    } else if (id == CUT || id == COPY) {
        if (copy_selection() && id == CUT && cursor != anchor)
            insert_text("", 0);
    } else if (id == PASTE) {
        char text[CIEL_CLIPBOARD_MAX];
        unsigned kind;
        int size = ciel_clipboard_get(text, sizeof(text), &kind);
        if (size > 0 && kind == CIEL_CLIPBOARD_TEXT)
            insert_text(text, (unsigned)size);
    }
    follow = mode == EDITING;
}

static unsigned position_at(int x, int y)
{
    unsigned row = y > DOC ? (unsigned)(y - DOC) / 16 : 0;
    unsigned line = top_line + row, offset = 0;
    while (line-- && offset < length) {
        offset = line_end(offset);
        if (offset < length)
            offset++;
    }
    unsigned end = line_end(offset);
    unsigned column = first_column(top_line + row, columns_visible());
    if (x > margin())
        column += (unsigned)(x - margin()) / 8;
    return cell_at(offset, end, column);
}

/* Read into the unused end of the arena. Back up only bytes that would
 * overlap the old document, and commit only after the revision check. */
static bool read_document(int fd, const char *name, uint64_t start, unsigned want)
{
    void *saved[CIEL_ARENA_MAX / CIEL_SHARED_MAX];
    unsigned at = capacity - want;
    unsigned overlap = length > at ? length - at : 0, backed = 0, done = 0;
    if (ciel_seek(fd, start) < 0)
        return false;
    move_gap(length);
    while (backed < overlap) {
        unsigned n = overlap - backed;
        if (n > CIEL_SHARED_MAX)
            n = CIEL_SHARED_MAX;
        int region = ciel_shared_create(n);
        if (region < 0)
            break;
        void *page = ciel_shared_map(region, CIEL_MAP_READ | CIEL_MAP_WRITE);
        ciel_close(region);
        if (!page)
            break;
        saved[backed / CIEL_SHARED_MAX] = page;
        memcpy(page, document + at + backed, n);
        backed += n;
    }
    while (backed == overlap && done < want) {
        int n = ciel_read(fd, document + at + done, want - done);
        if (n <= 0)
            break;
        done += n;
    }
    bool ok = done == want && ciel_file_current(name, fd) == 1;
    for (unsigned i = 0; i < backed; i += CIEL_SHARED_MAX) {
        void *page = saved[i / CIEL_SHARED_MAX];
        if (!ok)
            memcpy(document + at + i, page, backed - i < CIEL_SHARED_MAX ? backed - i : CIEL_SHARED_MAX);
        ciel_shared_unmap(page);
    }
    if (ok && want)
        memmove(document, document + at, want);
    return ok;
}

static void load_page(uint64_t start)
{
    unsigned want = file_size - start > 4096 ? 4096 : (unsigned)(file_size - start);
    if (!read_document(source, path, start, want)) {
        ciel_strlcpy(message, "Cannot load page; file changed or unavailable", sizeof(message));
        return;
    }
    length = gap_at = want;
    cursor = anchor = top_line = 0;
    offset = start;
    message[0] = 0;
}

static void open_document(const char *name, bool initial)
{
    int fd = ciel_open(name);
    if (initial && fd == CIEL_ERR_NOT_FOUND) {
        switch_document(name, -1);
        return;
    }
    ciel_dirent_t info;
    if (fd < 0 || ciel_stat(name, &info) != 1 || info.type != CIEL_DIRENT_FILE ||
        ciel_file_current(name, fd) != 1) {
        if (fd >= 0)
            ciel_close(fd);
        if (initial) {
            switch_document(name, -1);
            readonly = true;
        }
        ciel_strlcpy(message, "Cannot open document", sizeof(message));
        return;
    }
    bool paged = info.size > CIEL_ARENA_MAX || !reserve((unsigned)info.size);
    unsigned want = paged && info.size > 4096 ? 4096 : (unsigned)info.size;
    if ((paged && !reserve(4096)) || !read_document(fd, name, 0, want)) {
        ciel_close(fd);
        if (initial) {
            switch_document(name, -1);
            readonly = true;
        }
        ciel_strlcpy(message, "Cannot read document or file changed", sizeof(message));
        return;
    }
    switch_document(name, fd);
    file_size = info.size;
    readonly = paged;
    length = gap_at = want;
    unsigned end = line_end(0);
    crlf = end && end < length && byte_at(end - 1) == '\r';
}

static void edit_menu(int x, int y)
{
    static const ciel_popup_item_t items[] = {
        {"Undo         Ctrl+Z", "undo", UNDO}, {"Redo         Ctrl+Y", "redo", REDO},
        {"Cut          Ctrl+X", "cut", CUT}, {"Paste        Ctrl+V", "paste", PASTE},
        {"Copy         Ctrl+C", "copy", COPY}, {"Select all   Ctrl+A", "editor", SELECT_ALL}
    };
    unsigned first = readonly ? 4 : 0;
    ciel_widget_popup(&ui, x, y, items + first, sizeof(items) / sizeof(items[0]) - first);
}

static void shortcut(const ciel_gui_event_t *event)
{
    switch (event->ch | 32) {
    case 'a': action(&ui, SELECT_ALL, NULL); break;
    case 's': action(&ui, event->mods & CIEL_MOD_SHIFT ? SAVE_AS : SAVE, NULL); break;
    case 'o': action(&ui, OPEN, NULL); break;
    case 'n': action(&ui, NEW, NULL); break;
    case 'f': action(&ui, FIND, NULL); break;
    case 'g': action(&ui, NEXT_MATCH, NULL); break;
    case 'h': action(&ui, SUBSTITUTE, NULL); break;
    case 'l': action(&ui, GO_LINE, NULL); break;
    case 'z': action(&ui, UNDO, NULL); break;
    case 'y': action(&ui, REDO, NULL); break;
    case 'c': action(&ui, COPY, NULL); break;
    case 'x': action(&ui, CUT, NULL); break;
    case 'v': action(&ui, PASTE, NULL); break;
    }
}

int main(int argc, char **argv)
{
    if (argc > 1) {
        if (ciel_path(CIEL_PATH_CWD, argv[1], target, sizeof(target)) < 0)
            return 1;
        open_document(target, true);
    } else
        switch_document("", -1);
    bool roomy = ciel_widget_roomy();
    if (ciel_widget_open(&ui, "Text Editor",
                          roomy ? 660 : 500, roomy ? 400 : 320) < 0)
        return 1;
    ui.on_prepare = prepare;
    ui.on_paint = paint;
    ui.on_action = action;
    options[0].checked = numbers;
    ciel_widget_menus(&ui, menus, sizeof(menus) / sizeof(menus[0]));
    ciel_gui_hover(ui.handle, CIEL_GUI_SURFACE_MAX_HEIGHT);
    ciel_ioctl(0, CIEL_IOCTL_WINDOW_CONFIRM_CLOSE, ui.handle);
    render();
    ciel_gui_event_t event;
    while (!closing) {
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
        if (event.type == CIEL_GUI_CLOSE_REQUEST) {
            ui.popup.count = 0;
            if (mode == PICKING) {
                ciel_portal_cancel(&picker);
                mode = EDITING;
            } else if (mode == EDITING)
                action(&ui, CLOSE, NULL);
            else {
                ciel_gui_event_t cancel = {.type = CIEL_GUI_KEY, .code = CIEL_KEY_ESCAPE};
                modal_event(&cancel);
            }
            ciel_widget_flush(&ui);
            continue;
        }
        if (event.type == CIEL_GUI_RESIZE) {
            ui.popup.count = 0;
            render();
            continue;
        }
        if (event.type == CIEL_GUI_BLUR)
            dragging = false;
        if (mode != EDITING || ui.popup.count) {
            if (mode != EDITING)
                modal_event(&event);
            else
                ciel_widget_event(&ui, &event);
            ciel_widget_flush(&ui);
            continue;
        }
        if (ciel_widget_event(&ui, &event)) {
            ciel_widget_flush(&ui);
            continue;
        }
        if (finding && (event.type == CIEL_GUI_KEY ||
            (event.type == CIEL_GUI_MOUSE && event.y >= BAR && event.y < BAR+30))) {
            bool click = event.type == CIEL_GUI_MOUSE && (event.code & CIEL_GUI_MOUSE_LEFT);
            if ((event.type == CIEL_GUI_KEY && event.code == CIEL_KEY_ESCAPE) ||
                (click && event.x >= (int)ui.width-28))
                finding = false;
            else if (finding == SUBSTITUTE && event.type == CIEL_GUI_KEY && event.code == CIEL_KEY_TAB)
                second_field = !second_field;
            else if ((event.type == CIEL_GUI_KEY && event.code == CIEL_KEY_ENTER) ||
                     (click && event.x >= (int)ui.width - (finding == GO_LINE ? 80 : 132))) {
                bool alternate = click ? event.x < (int)ui.width-80 : (event.mods & CIEL_MOD_SHIFT);
                if (finding == GO_LINE)
                    go_line();
                else if (finding == SUBSTITUTE)
                    replace_matches(alternate);
                else
                    find_match(alternate);
            } else {
                if (click && finding == SUBSTITUTE)
                    second_field = event.x >= replacement_box().x;
                char *field = second_field ? substitute : finding == GO_LINE ? line_number : query;
                if (!ciel_input_event(second_field ? &replace_input : &search,
                                      second_field ? replacement_box() : search_box(), field,
                                      finding == GO_LINE ? sizeof(line_number) : sizeof(query), &event) &&
                    event.type == CIEL_GUI_KEY && (event.mods & CIEL_MOD_CTRL))
                    shortcut(&event);
            }
            render();
            continue;
        }
        if (event.type == CIEL_GUI_MOUSE && (event.code & 1) &&
            event.y >= BAR && event.y < BAR+30) {
            int tool = ciel_toolbar_at(&toolbar, event.x, event.y);
            if (tool >= 0) {
                action(&ui, tool + 1, NULL);
                ciel_widget_flush(&ui);
            }
            continue;
        }
        if (event.type == CIEL_GUI_MOUSE && (event.code & CIEL_GUI_MOUSE_RIGHT)) {
            dragging = false;
            edit_menu(event.x, event.y);
            ciel_widget_flush(&ui);
            continue;
        }
        if (event.type == CIEL_GUI_MOUSE &&
            !event.ch && event.y >= DOC-4 && event.y < (int)ui.height - FOOT) {
            if (event.code & CIEL_GUI_MOUSE_LEFT) {
                finding = false;
                if (event.x >= (int)ui.width-9 && total_lines > visible_count &&
                    ui.height > DOC+FOOT) {
                    top_line = event.y > DOC ? (event.y-DOC)*total_lines / (ui.height-DOC-FOOT) : 0;
                    ui.dirty = true;
                    ciel_widget_flush(&ui);
                    continue;
                }
                cursor = position_at(event.x, event.y);
                if (!(CIEL_MOUSE_KEYS(event.mods) & CIEL_MOD_SHIFT))
                    anchor = cursor;
                dragging = 1;
                render();
            } else if (dragging && (event.mods & CIEL_GUI_MOUSE_LEFT)) {
                cursor = position_at(event.x, event.y);
                render();
            } else if (dragging && (event.mods >> 8 & CIEL_GUI_MOUSE_LEFT)) {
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
        if (event.code == CIEL_KEY_ESCAPE) {
            action(&ui, CLOSE, NULL);
            ciel_widget_flush(&ui);
            continue;
        }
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
            shortcut(&event);
            ciel_widget_flush(&ui);
            continue;
        } else if (event.code == CIEL_KEY_LEFT && cursor) {
            cursor = previous_cell(cursor);
        } else if (event.code == CIEL_KEY_RIGHT && cursor < length) {
            cursor = next_cell(cursor);
        } else if (event.code == CIEL_KEY_UP) {
            move_vertical(0);
        } else if (event.code == CIEL_KEY_DOWN) {
            move_vertical(1);
        } else if (event.code == CIEL_KEY_PAGEUP ||
                   event.code == CIEL_KEY_PAGEDOWN) {
            unsigned rows = rows_visible();
            for (unsigned i = 0; i < rows; i++)
                move_vertical(event.code == CIEL_KEY_PAGEDOWN);
        } else if (event.code == CIEL_KEY_HOME) {
            cursor = line_start(cursor);
        } else if (event.code == CIEL_KEY_END) {
            cursor = line_end(cursor);
            if (cursor && cursor < length && byte_at(cursor - 1) == '\r')
                cursor--;
        } else if (event.code == CIEL_KEY_BACKSPACE ||
                   event.code == CIEL_KEY_DELETE) {
            if (!readonly && cursor == anchor) {
                if (event.code == CIEL_KEY_BACKSPACE && cursor)
                    anchor = previous_cell(cursor);
                if (event.code == CIEL_KEY_DELETE && cursor < length)
                    anchor = next_cell(cursor);
            }
            if (cursor != anchor)
                insert_text("", 0);
        } else if (event.code == CIEL_KEY_ENTER) {
            insert_text(crlf ? "\r\n" : "\n", crlf ? 2 : 1);
        } else if ((event.ch >= 32 && event.ch < 127) || event.ch >= 160) {
            char bytes[4];
            unsigned n = ciel_utf8_encode(event.ch, bytes);
            if (n)
                insert_text(bytes, n);
        } else if (event.code == CIEL_KEY_TAB) {
            insert_text("    ", 4);
        }
        if (!(event.mods & CIEL_MOD_SHIFT) &&
            !(event.mods & CIEL_MOD_CTRL))
            anchor = cursor;
        if (local) {
            follow = true;
            ciel_widget_invalidate(&ui, (int)ui.width-90, BAR+30, 90, 26);
            ui.dirty_footer = 22;
            ciel_widget_flush(&ui);
        } else
            render();
    }
    ciel_widget_close(&ui);
    return 0;
}
