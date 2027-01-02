#include "brush.h"
#include "files.h"
#include <ciel/msgbox.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

editor_t app;
static ciel_file_portal_t picker;
static int source = -1, replacement = -1;
static bool quitting;
static const char memory[] = "Not enough memory. Try a smaller image.";
static const int sizes[] = {1, 3, 5, 7, 9, 13, 17, 23, 31};
static int widths[TOOLS] = {1, 1, 1, 7, 9, 1, 13, 1, 1, 1, 1, 1, 1, 1};
static struct {
    int button, x, y, last_x, last_y, offset_x, offset_y;
    bool moving;
    pen_t pen;
} drag;

#define ITEM(label, id) {label, id, false, false}
static const ciel_menu_item_t file_menu[] = {
    ITEM("New...          Ctrl+N", NEW), ITEM("Open...         Ctrl+O", OPEN),
    ITEM("Save            Ctrl+S", SAVE), ITEM("Save as...  Ctrl+Shift+S", SAVE_AS),
    ITEM("Exit            Alt+F4", QUIT)};
static ciel_menu_item_t edit_menu[] = {
    ITEM("Undo           Ctrl+Z", UNDO),  ITEM("Redo           Ctrl+Y", REDO),
    ITEM("Cut            Ctrl+X", CUT),   ITEM("Copy           Ctrl+C", COPY),
    ITEM("Paste          Ctrl+V", PASTE), ITEM("Paste from...", INSERT),
    ITEM("Select all     Ctrl+A", ALL),   ITEM("Delete            Del", DELETE_AREA)};
static ciel_menu_item_t image_menu[] = {ITEM("Crop to selection", CROP), ITEM("Canvas size...", RESIZE),
                                        ITEM("Clear canvas", CLEAR), ITEM("Filled shapes", FILLED),
                                        ITEM("Brush tip", TIP)};
static ciel_menu_item_t view_menu[] = {
    ITEM("Zoom in         +", ZOOM_IN), ITEM("Zoom out        -", ZOOM_OUT),
    ITEM("Actual size     1", NORMAL), ITEM("Fit image       0", FIT), ITEM("Pixel grid      G", GRID)};
static const ciel_menu_item_t color_menu[] = {
    ITEM("Edit colors...     C", COLOR), ITEM("Swap colors        X", SWAP),
    ITEM("Transparent ink    T", TRANSPARENT), ITEM("Next palette", PALETTE)};
static const ciel_menu_item_t help_menu[] = {ITEM("Quick reference", HELP)};
static const ciel_menu_t menus[] = {CIEL_MENU("File", file_menu),    CIEL_MENU("Edit", edit_menu),
                                    CIEL_MENU("Image", image_menu),  CIEL_MENU("View", view_menu),
                                    CIEL_MENU("Colors", color_menu), CIEL_MENU("Help", help_menu)};

static rect_t whole(void)
{
    return (rect_t){0, 0, app.doc.image.w, app.doc.image.h};
}

static void reset_view(void)
{
    app.selection = (rect_t){0};
    app.pan_x = app.pan_y = 0;
    app.fit = true;
    app.ui.dirty = true;
}

static void select_tool(enum tool tool)
{
    app.pen.tool = tool;
    app.pen.size = widths[tool];
    if (tool != SELECT)
        app.selection = (rect_t){0};
}

static bool commit(void)
{
    if (commit_edit(&app.doc))
        return true;
    app.message = memory;
    app.ui.dirty = true;
    return false;
}

static void cancel_float(void)
{
    free(app.floating.pixels);
    app.floating = (image_t){0};
    app.cutout = (rect_t){0};
    app.selection = (rect_t){0};
    app.message = NULL;
    app.ui.dirty = true;
}

static bool place(void)
{
    if (!app.floating.pixels)
        return true;
    if (!begin_edit(&app.doc)) {
        app.message = memory;
        return false;
    }
    if (app.cutout.w)
        clear_area(&app.doc, app.cutout);
    paste(&app.doc, app.floating, app.selection.x, app.selection.y);
    if (!commit())
        return false;
    cancel_float();
    return true;
}

static void floating(image_t im, int x, int y)
{
    select_tool(SELECT);
    app.floating = im;
    app.selection = (rect_t){x, y, im.w, im.h};
    app.message = "Drag to place. Enter: apply   Esc: cancel";
    app.ui.dirty = true;
}

static void open_image(void)
{
    image_t next;
    int fd, rc = read_image(app.target, &next, &fd);
    if (rc) {
        app.message = ciel_strerror(rc);
        return;
    }
    if (source >= 0)
        ciel_close(source);
    source = fd;
    strlcpy(app.path, app.target, sizeof(app.path));
    replace_image(&app.doc, next);
    reset_view();
}

static void release_target(void)
{
    if (replacement >= 0 && replacement != source)
        ciel_close(replacement);
    replacement = -1;
}

static void save(bool flatten)
{
    image_t im = app.doc.image;
    if (output_format(app.target) == BMP && !flatten)
        for (int i = 0; i < im.w * im.h; i++)
            if ((im.pixels[i] >> 24) != 255) {
                if (ciel_msgbox("BMP does not support transparency",
                                "Transparent pixels will appear on white.\nContinue saving as BMP?",
                                CIEL_MB_ACCEPT | CIEL_MB_CANCEL,
                                CIEL_MB_ICON_INFO) != CIEL_MB_ACCEPT) {
                    release_target();
                    return;
                }
                flatten = true;
                break;
            }
    int rc = write_image(app.target, replacement, im);
    release_target();
    if (rc == CIEL_ERR_MESSAGE_SIZE) {
        app.message = "Encoded image exceeds 8 MiB";
        return;
    }
    if (rc) {
        app.message = rc == CIEL_ERR_BUSY || rc == CIEL_ERR_EXISTS
                          ? "File changed on disk. Use Save as."
                          : ciel_strerror(rc);
        return;
    }
    if (source < 0 || strcmp(app.path, app.target)) {
        if (source >= 0)
            ciel_close(source);
        strlcpy(app.path, app.target, sizeof(app.path));
        source = ciel_open(app.path);
    }
    app.doc.saved = flatten ? UINT32_MAX : app.doc.revision;
    app.message = flatten ? "BMP saved on white. PNG keeps alpha." : "Saved";
}

static void save_as(void)
{
    char *name = strrchr(app.target, '/');
    if (name && !strchr(name, '.') && strlen(app.target) + 4 < sizeof(app.target))
        strcat(app.target, ".png");
    if (output_format(app.target) == UNKNOWN) {
        app.message = "Choose .png, .webp or .bmp";
        return;
    }
    if (source >= 0 && !strcmp(app.path, app.target)) {
        replacement = source;
        save(false);
        return;
    }
    replacement = ciel_open(app.target);
    if (replacement >= 0) {
        char body[320];
        snprintf(body, sizeof(body), "%s\n\nThis file already exists. Replace it?", app.target);
        if (ciel_msgbox("Replace existing file?", body,
                        CIEL_MB_REPLACE | CIEL_MB_CANCEL,
                        CIEL_MB_ICON_WARNING) == CIEL_MB_REPLACE)
            save(false);
        else
            release_target();
    } else if (replacement == CIEL_ERR_NOT_FOUND) {
        replacement = -1;
        save(false);
    } else
        app.message = ciel_strerror(replacement);
}

static void browse(int id)
{
    bool saving = id == SAVE_AS;
    char initial[CIEL_PATH_MAX];
    strlcpy(initial, app.path, sizeof(initial));
    if (saving && !initial[0])
        ciel_path(CIEL_PATH_PICTURES, "Untitled.png", initial, sizeof(initial));
    if (saving && output_format(initial) == UNKNOWN) {
        char *dot = strrchr(initial, '.');
        if (dot && dot > strrchr(initial, '/') && dot - initial + 5 <= CIEL_PATH_MAX)
            strcpy(dot, ".png");
    }
    int rc = ciel_portal_beside(&picker, saving ? CIEL_FILE_SAVE : CIEL_FILE_OPEN, initial,
                                CIEL_PATH_PICTURES, saving ? "png,webp,bmp" : "png,webp,bmp,jpg,jpeg");
    if (rc)
        app.message = ciel_strerror(rc);
    else {
        app.command = id;
        app.modal = PICKING;
        app.message = saving ? "Save as .png, .webp or .bmp" : NULL;
    }
}

static void dimensions(int id)
{
    app.modal = DIMENSIONS;
    app.command = id;
    app.field = 0;
    snprintf(app.input[0], sizeof(app.input[0]), "%d", id == NEW ? 512 : app.doc.image.w);
    snprintf(app.input[1], sizeof(app.input[1]), "%d", id == NEW ? 320 : app.doc.image.h);
    for (int i = 0; i < 2; i++)
        ciel_input_begin(&app.edit[i], app.input[i], true);
}

static void request(int id, bool confirmed)
{
    if (!confirmed && app.doc.revision != app.doc.saved) {
        if (ciel_msgbox("Discard unsaved changes?",
                        "Changes since the last save will be lost.",
                        CIEL_MB_DISCARD | CIEL_MB_CANCEL,
                        CIEL_MB_ICON_WARNING) != CIEL_MB_DISCARD)
            return;
    }
    if (id == OPEN)
        open_image();
    else if (id == NEW)
        dimensions(NEW);
    else
        quitting = true;
}

static void zoom(int id, int x, int y)
{
    rect_t old = paper();
    app.fit = id == FIT;
    if (id == NORMAL || id == FIT) {
        app.zoom = SCALE;
        app.pan_x = app.pan_y = 0;
    } else {
        int z = app.zoom;
        app.zoom = id == ZOOM_IN ? min(16 * SCALE, z * 2) : max(1, z / 2);
        if (inside(old, x, y)) {
            int dx = x - old.x, dy = y - old.y;
            app.pan_x += dx - dx * app.zoom / z + (old.w * app.zoom / z - old.w) / 2;
            app.pan_y += dy - dy * app.zoom / z + (old.h * app.zoom / z - old.h) / 2;
        }
    }
    app.ui.dirty = true;
}

void command(unsigned id)
{
    app.ui.dirty = true;
    app.message = NULL;
    if (drag.button)
        return;
    if (id == UNDO && app.floating.pixels) {
        cancel_float();
        return;
    }
    if ((id < ZOOM_IN || id > GRID) && !place())
        return;
    if (id >= TOOL && id < TOOL + TOOLS) {
        select_tool(id - TOOL);
        return;
    }
    rect_t area = app.selection.w ? app.selection : whole();
    switch (id) {
    case NEW:
    case QUIT: request(id, false); break;
    case OPEN:
    case INSERT:
    case SAVE_AS: browse(id); break;
    case SAVE:
        if (source < 0 || output_format(app.path) == UNKNOWN)
            browse(SAVE_AS);
        else {
            strlcpy(app.target, app.path, sizeof(app.target));
            replacement = source;
            save(false);
        }
        break;
    case UNDO:
    case REDO: {
        image_t prev = app.doc.image;
        history(&app.doc, id == REDO);
        app.selection = (rect_t){0};
        if (app.doc.image.w != prev.w || app.doc.image.h != prev.h)
            reset_view();
        break;
    }
    case ALL:
        select_tool(SELECT);
        app.selection = whole();
        break;
    case CUT:
    case COPY: {
        int rc = copy_image(app.doc.image, area);
        if (rc)
            app.message = ciel_strerror(rc);
        else if (id == COPY)
            app.message = "Copied";
        else
            command(DELETE_AREA);
        break;
    }
    case CLEAR:
    case DELETE_AREA:
        if (!begin_edit(&app.doc))
            app.message = memory;
        else {
            clear_area(&app.doc, id == CLEAR ? whole() : area);
            commit();
            app.selection = (rect_t){0};
        }
        break;
    case PASTE: {
        image_t im;
        int rc = clipboard_image(&im);
        if (rc)
            app.message =
                rc == CIEL_ERR_INVALID ? "Copy an image or use Paste from..." : ciel_strerror(rc);
        else
            floating(im, area.x, area.y);
        break;
    }
    case RESIZE: dimensions(RESIZE); break;
    case CROP:
        if (app.selection.w && resize_image(&app.doc, area))
            reset_view();
        else
            app.message = app.selection.w ? memory : "Select a region first";
        break;
    case FILLED: app.pen.filled = !app.pen.filled; break;
    case GRID: app.grid = !app.grid; break;
    case NORMAL:
    case ZOOM_IN:
    case ZOOM_OUT:
    case FIT: zoom(id, (app.ui.width + LEFT) / 2, (app.ui.height + TOP - FOOT) / 2); break;
    case COLOR: start_mixer(); break;
    case TRANSPARENT:
        app.fg = 0;
        app.message = "Transparent ink erases pixels";
        break;
    case SWAP: {
        uint32_t swap = app.bg;
        app.bg = app.fg;
        app.fg = swap;
        break;
    }
    case BIGGER:
    case SMALLER: {
        int i = 0, last = sizeof(sizes) / sizeof(sizes[0]) - 1;
        while (i < last && sizes[i] < app.pen.size)
            i++;
        app.pen.size = widths[app.pen.tool] = sizes[clamp(i + (id == BIGGER ? 1 : -1), 0, last)];
        break;
    }
    case TIP: app.pen.tip = (app.pen.tip + 1) % 3; break;
    case PALETTE: next_palette(); break;
    case HELP:
        ciel_msgbox("Brush - Quick Reference",
                    "Left / right button: primary / secondary color.\n"
                    "Click the overlapping colors to swap them (X).\n"
                    "Checkerboard or alpha 0: draw transparent pixels.\n"
                    "Click + to store a color. Right-click to replace.\n"
                    "B brush   P pencil   E eraser   F fill   I picker\n"
                    "[ ] stroke size   Wheel zoom   H pan   G grid\n"
                    "Drag a selection, then Ctrl+C / X / V to paste.\n"
                    "Paste also accepts image files copied in Files.\n"
                    "Enter places a floating image. Esc cancels.\n"
                    "Save as .png or .webp to preserve transparency.",
                    CIEL_MB_OK, CIEL_MB_ICON_INFO);
        break;
    }
}

static void action(ciel_widget_view_t *v, unsigned id, void *context)
{
    (void)v;
    (void)context;
    command(id);
}

static void file_event(void)
{
    int choice = ciel_portal_poll(&picker);
    if (choice == CIEL_DIALOG_WAIT)
        return;
    app.ui.dirty = true;
    app.modal = NONE;
    app.message = NULL;
    if (choice == CIEL_DIALOG_CANCEL)
        return;
    if (choice < 0 || ciel_portal_result(&picker, 0, app.target, sizeof(app.target))) {
        app.message = "File dialog failed";
        return;
    }
    if (app.command == OPEN)
        request(OPEN, false);
    else if (app.command == SAVE_AS)
        save_as();
    else {
        image_t im;
        int rc = read_image(app.target, &im, NULL);
        if (rc)
            app.message = ciel_strerror(rc);
        else
            floating(im, app.selection.x, app.selection.y);
    }
}

static void apply_size(void)
{
    int values[2];
    for (int i = 0; i < 2; i++) {
        char *end;
        long n = strtol(app.input[i], &end, 10);
        if (*end || n < 1 || n > 4096) {
            app.modal = DIMENSIONS;
            app.message = "Use dimensions from 1 to 4096";
            return;
        }
        values[i] = n;
    }
    int w = values[0], h = values[1];
    if (app.command == NEW) {
        image_t im = image_create(w, h);
        if (!im.pixels) {
            app.message = memory;
            return;
        }
        if (!app.transparent)
            memset(im.pixels, 255, w * h * 4);
        replace_image(&app.doc, im);
        if (source >= 0)
            ciel_close(source);
        source = -1;
        app.path[0] = 0;
    } else if (!resize_image(&app.doc, (rect_t){0, 0, w, h})) {
        app.message = memory;
        return;
    }
    reset_view();
}

static void label(void)
{
    if (!begin_edit(&app.doc)) {
        app.message = memory;
        return;
    }
    const font_t *font = font_monospace();
    int factor = clamp(drag.pen.size / 2 + 1, 1, 8);
    for (int i = 0; app.input[0][i]; i++) {
        const uint8_t *glyph = font_glyph(font, (unsigned char)app.input[0][i]);
        for (int y = 0; y < 16 * factor; y++)
            for (int x = 0; x < 8 * factor; x++)
                if (glyph[y / factor] & (128 >> (x / factor)))
                    pixel(&app.doc, drag.x + i * 8 * factor + x, drag.y + y, drag.pen.color);
    }
    commit();
}

static void modal_event(const ciel_gui_event_t *e)
{
    if (app.modal == PICKING) {
        file_event();
        return;
    }
    if (e->type != CIEL_GUI_MOUSE && e->type != CIEL_GUI_KEY)
        return;
    ciel_dialog_t d = dialog();
    ciel_box_t b = d.box;
    enum modal mode = app.modal;
    bool fields = mode == DIMENSIONS || mode == LABEL;
    int choice = ciel_dialog_event(d, e);
    app.ui.dirty = true;
    if (mode == MIXER && mixer_event(e, (rect_t){b.x, b.y, b.width, b.height}))
        return;
    if (fields && e->type == CIEL_GUI_KEY && e->code == CIEL_KEY_ENTER)
        choice = CIEL_DIALOG_ACCEPT;
    if (choice == CIEL_DIALOG_WAIT && fields) {
        int i = app.field;
        if (mode == DIMENSIONS) {
            if (e->type == CIEL_GUI_MOUSE && (e->code & CIEL_GUI_MOUSE_LEFT)) {
                if (app.command == NEW && e->y >= b.y + 98 && e->y <= b.y + 128 && e->x >= b.x + 10 &&
                    e->x <= b.x + 320) {
                    app.transparent = !app.transparent;
                    return;
                }
                i = e->x >= b.x + 205;
            } else if (e->type == CIEL_GUI_KEY && e->code == CIEL_KEY_TAB) {
                app.field ^= 1;
                ciel_input_begin(&app.edit[app.field], app.input[app.field], true);
                return;
            }
        }
        app.field = i;
        ciel_input_event(&app.edit[i], field_box(i), app.input[i],
                         mode == LABEL ? sizeof(app.input[i]) : 6, e);
    }
    if (choice == CIEL_DIALOG_WAIT)
        return;
    app.modal = NONE;
    if (choice == CIEL_DIALOG_CANCEL) {
        release_target();
        return;
    }
    switch (mode) {
    case DIMENSIONS: apply_size(); break;
    case LABEL: label(); break;
    case MIXER: accept_mixer(); break;
    default: break;
    }
}

static void keyboard(const ciel_gui_event_t *e)
{
    unsigned k = e->ch | 32u;
    if (e->code == CIEL_KEY_ESCAPE) {
        cancel_edit(&app.doc);
        if (drag.button)
            ciel_gui_timer(app.ui.handle, 0);
        drag.button = 0;
        cancel_float();
    } else if (drag.button)
        return;
    else if (e->code == CIEL_KEY_ENTER)
        place();
    else if (e->mods & CIEL_MOD_CTRL) {
        bool shift = e->mods & CIEL_MOD_SHIFT;
        switch (k) {
        case 'z': command(shift ? REDO : UNDO); break;
        case 'y': command(REDO); break;
        case 'a': command(ALL); break;
        case 'n': command(NEW); break;
        case 'o': command(OPEN); break;
        case 's': command(shift ? SAVE_AS : SAVE); break;
        case 'c': command(COPY); break;
        case 'x': command(CUT); break;
        case 'v': command(shift ? INSERT : PASTE); break;
        }
    } else if (e->code == CIEL_KEY_DELETE && (app.selection.w || app.floating.pixels)) {
        if (app.floating.pixels)
            cancel_float();
        else
            command(DELETE_AREA);
    } else if (e->ch == '[' || e->ch == ']')
        command(e->ch == '[' ? SMALLER : BIGGER);
    else {
        switch (k) {
        case 'x': command(SWAP); break;
        case 'c': command(COLOR); break;
        case 't': command(TRANSPARENT); break;
        case 'g': command(GRID); break;
        case '=':
        case '+': command(ZOOM_IN); break;
        case '-': command(ZOOM_OUT); break;
        case '0': command(FIT); break;
        case '1': command(NORMAL); break;
        default: {
            const char *keys = "sipbafe";
            const char *p = strchr(keys, k);
            if (p && *p)
                command(TOOL + (p - keys));
            else if (k == 'l')
                command(TOOL + LINE);
            else if (k == 'h')
                command(TOOL + HAND);
            else if (k == 'r')
                command(TOOL + RECTANGLE);
            else if (k == 'o')
                command(TOOL + ELLIPSE);
        }
        }
    }
}

static void point(rect_t r, int x, int y, int *sx, int *sy)
{
    *sx = clamp(x - r.x, 0, r.w - 1) * app.doc.image.w / r.w;
    *sy = clamp(y - r.y, 0, r.h - 1) * app.doc.image.h / r.h;
}

static void damage(int x, int y)
{
    rect_t r = paper();
    int padding = drag.pen.size + 5;
    int x0 = min(x, drag.last_x) - padding, y0 = min(y, drag.last_y) - padding;
    int dx = abs(x - drag.last_x) + 2 * padding, dy = abs(y - drag.last_y) + 2 * padding;
    ciel_widget_invalidate(&app.ui, r.x + x0 * r.w / app.doc.image.w, r.y + y0 * r.h / app.doc.image.h,
                           dx * r.w / app.doc.image.w + 3, dy * r.h / app.doc.image.h + 3);
    ciel_widget_invalidate(&app.ui, 0, app.ui.height - 24, app.ui.width, 24);
}

static void track(int px, int py, bool done)
{
    int x, y;
    point(paper(), px, py, &x, &y);
    enum tool tool = drag.pen.tool;
    if (tool == HAND) {
        app.pan_x = px - drag.offset_x;
        app.pan_y = py - drag.offset_y;
        app.ui.dirty = true;
    } else if (tool == SELECT) {
        if (drag.moving) {
            rect_t *r = &app.selection;
            r->x = clamp(x - drag.offset_x, 1 - r->w, app.doc.image.w - 1);
            r->y = clamp(y - drag.offset_y, 1 - r->h, app.doc.image.h - 1);
        } else
            app.selection =
                (rect_t){min(x, drag.x), min(y, drag.y), abs(x - drag.x) + 1, abs(y - drag.y) + 1};
        app.ui.dirty = true;
    } else if (tool >= LINE && tool <= TRIANGLE) {
        cancel_edit(&app.doc);
        if (!begin_edit(&app.doc)) {
            app.message = memory;
            drag.button = 0;
        } else
            shape(&app.doc, drag.pen, drag.x, drag.y, x, y);
        app.ui.dirty = true;
    } else {
        stroke(&app.doc, drag.pen, drag.last_x, drag.last_y, x, y);
        damage(x, y);
    }
    drag.last_x = x;
    drag.last_y = y;
    if (done || app.doc.failed) {
        if (app.doc.active)
            commit();
        if (tool == SPRAY)
            ciel_gui_timer(app.ui.handle, 0);
        drag.button = 0;
    }
}

static void press(const ciel_gui_event_t *e)
{
    int x, y;
    bool right = e->code & CIEL_GUI_MOUSE_RIGHT;
    rect_t r = paper();
    app.message = NULL;
    if (palette_click(e->x, e->y, right)) {
        app.ui.dirty = true;
        return;
    }
    int id = button_at(e->x, e->y);
    if (id) {
        command(id);
        return;
    }
    if (e->x < LEFT || e->y < TOP || e->y >= (int)app.ui.height - FOOT ||
        (!inside(r, e->x, e->y) && app.pen.tool != HAND))
        return;
    point(r, e->x, e->y, &x, &y);
    drag.x = drag.last_x = x;
    drag.y = drag.last_y = y;
    drag.pen = app.pen;
    drag.pen.color = right ? app.bg : app.fg;
    drag.moving = false;
    app.ui.dirty_footer = 24;
    switch (drag.pen.tool) {
    case ZOOM: zoom(right ? ZOOM_OUT : ZOOM_IN, e->x, e->y); return;
    case HAND:
        drag.offset_x = e->x - app.pan_x;
        drag.offset_y = e->y - app.pan_y;
        break;
    case SELECT:
        if (!app.floating.pixels && inside(app.selection, x, y)) {
            image_t part = extract(app.doc.image, app.selection);
            if (!part.pixels) {
                app.message = memory;
                app.ui.dirty = true;
                return;
            }
            app.cutout = app.selection;
            floating(part, app.selection.x, app.selection.y);
        }
        if (app.floating.pixels) {
            if (!inside(app.selection, x, y)) {
                place();
                return;
            }
            drag.moving = true;
            drag.offset_x = x - app.selection.x;
            drag.offset_y = y - app.selection.y;
        }
        break;
    case PICK: {
        uint32_t color = app.doc.image.pixels[y * app.doc.image.w + x];
        if (right)
            app.bg = color;
        else
            app.fg = color;
        app.ui.dirty = true;
        return;
    }
    case TEXT:
        app.modal = LABEL;
        app.input[0][0] = 0;
        app.field = 0;
        ciel_input_begin(&app.edit[0], app.input[0], false);
        app.ui.dirty = true;
        return;
    case LINE:
    case RECTANGLE:
    case ELLIPSE:
    case TRIANGLE: break;
    default:
        if (!begin_edit(&app.doc)) {
            app.message = memory;
            app.ui.dirty = true;
            return;
        }
        if (drag.pen.tool == BUCKET) {
            flood(&app.doc, x, y, drag.pen.color);
            commit();
            app.ui.dirty = true;
            return;
        }
        if (drag.pen.tool == SPRAY)
            ciel_gui_timer(app.ui.handle, 50);
    }
    drag.button = right ? CIEL_GUI_MOUSE_RIGHT : CIEL_GUI_MOUSE_LEFT;
    track(e->x, e->y, false);
}

static void event(const ciel_gui_event_t *e)
{
    if (e->type == CIEL_GUI_CLOSE_REQUEST) {
        if (app.modal == PICKING) {
            ciel_portal_cancel(&picker);
            app.modal = NONE;
        } else if (app.modal != NONE) {
            release_target();
            app.modal = NONE;
        } else
            command(QUIT);
        app.ui.dirty = true;
        return;
    }
    if (e->type == CIEL_GUI_RESIZE)
        app.ui.dirty = true;
    if (app.modal != NONE) {
        modal_event(e);
        return;
    }
    if (drag.button && (e->type == CIEL_GUI_BLUR || (e->type == CIEL_GUI_HOVER && e->x < 0))) {
        if (app.doc.active)
            commit();
        ciel_gui_timer(app.ui.handle, 0);
        drag.button = 0;
        app.ui.dirty = true;
    }
    if (e->type == CIEL_GUI_HOVER && drag.button == CIEL_GUI_MOUSE_RIGHT) {
        track(e->x, e->y, false);
        return;
    }
    if (e->type == CIEL_GUI_TIMER && drag.button && drag.pen.tool == SPRAY) {
        stroke(&app.doc, drag.pen, drag.last_x, drag.last_y, drag.last_x, drag.last_y);
        damage(drag.last_x, drag.last_y);
        return;
    }
    if (e->type == CIEL_GUI_MOUSE && drag.button) {
        track(e->x, e->y, !(e->mods & drag.button));
        return;
    }
    if (e->type == CIEL_GUI_HOVER || e->type == CIEL_GUI_MOUSE) {
        app.hover_x = e->x;
        app.hover_y = e->y;
        int hot = button_at(e->x, e->y);
        if (app.hot != hot) {
            app.hot = hot;
            ciel_widget_invalidate(&app.ui, 0, 24, app.ui.width, TOP - 24);
            ciel_widget_invalidate(&app.ui, 0, TOP, LEFT, app.ui.height - TOP);
        }
        ciel_widget_invalidate(&app.ui, 0, app.ui.height - 24, app.ui.width, 24);
    }
    edit_menu[0].disabled = !app.doc.undo && !app.floating.pixels;
    edit_menu[1].disabled = !app.doc.redo;
    image_menu[0].disabled = !app.selection.w || app.floating.pixels;
    image_menu[3].checked = app.pen.filled;
    view_menu[3].checked = app.fit;
    view_menu[4].checked = app.grid;
    if (ciel_widget_event(&app.ui, e) || app.ui.menu.open >= 0)
        return;
    if (e->type == CIEL_GUI_KEY)
        keyboard(e);
    else if (e->type == CIEL_GUI_MOUSE && e->ch)
        zoom((int)e->ch > 0 ? ZOOM_IN : ZOOM_OUT, e->x, e->y);
    else if (e->type == CIEL_GUI_MOUSE && (e->code & 3))
        press(e);
    else if (e->type == CIEL_GUI_DROP) {
        char paths[CIEL_DROP_MAX];
        if (ciel_gui_drop_read(app.ui.handle, e->code, paths, sizeof(paths)) > 0 && place()) {
            image_t im;
            int rc = read_image(paths, &im, NULL);
            if (rc)
                app.message = ciel_strerror(rc);
            else {
                int x, y;
                point(paper(), e->x, e->y, &x, &y);
                floating(im, x, y);
            }
            app.ui.dirty = true;
        }
    }
}

int main(int argc, char **argv)
{
    app.fg = 0xff151627;
    app.bg = 0xffffffff;
    select_tool(PENCIL);
    load_palette();
    load_tools();
    if (argc > 1 && !ciel_path(CIEL_PATH_CWD, argv[1], app.target, sizeof(app.target)))
        open_image();
    if (!app.doc.image.pixels) {
        app.doc.image = image_create(512, 320);
        if (!app.doc.image.pixels)
            app.doc.image = image_create(256, 160);
        if (!app.doc.image.pixels)
            return 1;
        memset(app.doc.image.pixels, 255, app.doc.image.w * app.doc.image.h * 4);
    }
    if (ciel_widget_open(&app.ui, "Brush", 710, 520) < 0)
        return 1;
    reset_view();
    app.ui.on_paint = paint_window;
    app.ui.on_prepare = prepare_view;
    app.ui.on_action = action;
    ciel_widget_menus(&app.ui, menus, sizeof(menus) / sizeof(*menus));
    ciel_gui_hover(app.ui.handle, CIEL_GUI_SURFACE_MAX_HEIGHT);
    ciel_gui_drop_target(app.ui.handle, CIEL_DROP_FILES);
    ciel_ioctl(0, CIEL_IOCTL_WINDOW_CONFIRM_CLOSE, app.ui.handle);
    ciel_gui_event_t e;
    while (!quitting && ciel_widget_pump(&app.ui, &e) == 1 && e.type != CIEL_GUI_CLOSE)
        event(&e);
    ciel_portal_cancel(&picker);
    release_target();
    ciel_widget_close(&app.ui);
    return 0;
}
