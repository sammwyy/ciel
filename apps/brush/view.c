#include "brush.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *const tool_names[TOOLS] = {"Select",  "Eyedropper", "Pencil",    "Brush", "Airbrush",
                                       "Fill",    "Eraser",     "Text",      "Line",  "Rectangle",
                                       "Ellipse", "Triangle",   "Magnifier", "Hand"};
static const struct {
    int id, x;
    const char *icon;
} bar[] = {{NEW, 6, "new"},     {OPEN, 34, "folder_open"}, {SAVE, 62, "save"},  {UNDO, 101, "undo"},
           {REDO, 129, "redo"}, {CUT, 168, "cut"},         {COPY, 196, "copy"}, {PASTE, 224, "paste"}};
static uint32_t *icons;
static char status[128], info[56], dimension[48], size_label[16], zoom_label[16];

void load_tools(void)
{
    char path[CIEL_PATH_MAX];
    if (ciel_path(CIEL_APP_BUNDLE, "assets/tools.argb", path, sizeof(path)))
        return;
    int fd = ciel_open(path);
    if (fd < 0)
        return;
    unsigned size = TOOLS * 20 * 20 * 4;
    icons = malloc(size);
    unsigned used = 0;
    while (icons && used < size) {
        int n = ciel_read(fd, (uint8_t *)icons + used, size - used);
        if (n <= 0)
            break;
        used += n;
    }
    if (used != size) {
        free(icons);
        icons = NULL;
    }
    ciel_close(fd);
}

rect_t paper(void)
{
    image_t im = app.doc.image;
    int avail_w = (int)app.ui.width - LEFT, avail_h = (int)app.ui.height - TOP - FOOT;
    if (app.fit)
        app.zoom = clamp(min((avail_w - 22) * SCALE / im.w, (avail_h - 22) * SCALE / im.h), 1, SCALE);
    int w = max(1, im.w * app.zoom / SCALE), h = max(1, im.h * app.zoom / SCALE);
    int limit_x = max(0, (w - avail_w) / 2 + 12), limit_y = max(0, (h - avail_h) / 2 + 12);
    app.pan_x = clamp(app.pan_x, -limit_x, limit_x);
    app.pan_y = clamp(app.pan_y, -limit_y, limit_y);
    return (rect_t){LEFT + (avail_w - w) / 2 + app.pan_x, TOP + (avail_h - h) / 2 + app.pan_y, w, h};
}

static int tool_step(void)
{
    return clamp(((int)app.ui.height - TOP - FOOT - 10) / 7, 20, 32);
}

int button_at(int x, int y)
{
    int w = app.ui.width, step = tool_step();
    if (inside((rect_t){5, TOP + 6, 62, step * 7}, x, y))
        return TOOL + ((y - TOP - 6) / step) * 2 + (x >= 36);
    if (y < 26 || y > 54)
        return 0;
    if (w >= 560) {
        if (x >= w - 118 && x < w - 90)
            return ZOOM_OUT;
        if (x >= w - 33 && x < w - 5)
            return ZOOM_IN;
        if (x >= w - 90 && x < w - 33)
            return NORMAL;
    }
    if (w >= 650 && x >= 437 && x < 512)
        return FILLED;
    if (w >= 540 && x >= 363 && x < 427)
        return TIP;
    if (w >= 480 && x >= 263 && x < 290)
        return SMALLER;
    if (w >= 480 && x >= 332 && x < 359)
        return BIGGER;
    for (unsigned i = 0; i < sizeof(bar) / sizeof(*bar); i++)
        if (x >= bar[i].x && x < bar[i].x + 26)
            return bar[i].id;
    return 0;
}

static const char *hint(int action)
{
    if (action >= TOOL)
        return tool_names[action - TOOL];
    switch (action) {
    case NEW: return "New image (Ctrl+N)";
    case OPEN: return "Open image (Ctrl+O)";
    case SAVE: return "Save (Ctrl+S)";
    case UNDO: return "Undo (Ctrl+Z)";
    case REDO: return "Redo (Ctrl+Y)";
    case CUT: return "Cut (Ctrl+X)";
    case COPY: return "Copy (Ctrl+C)";
    case PASTE: return "Paste image (Ctrl+V)";
    case NORMAL: return "Actual size";
    case ZOOM_IN: return "Zoom in";
    case ZOOM_OUT: return "Zoom out";
    case BIGGER: return "Wider stroke (])";
    case SMALLER: return "Narrower stroke ([)";
    case TIP: return "Change brush tip";
    case FILLED: return "Toggle filled shapes";
    default: return NULL;
    }
}

void prepare_view(ciel_widget_view_t *v, void *ctx)
{
    (void)v;
    (void)ctx;
    image_t im = app.doc.image;
    rect_t r = paper();
    const char *name = strrchr(app.path, '/');
    const char *msg = hint(app.hot);
    if (!msg)
        msg = app.message;
    if (msg)
        snprintf(status, sizeof(status), "%s", msg);
    else
        snprintf(status, sizeof(status), "%s   %s%s", tool_names[app.pen.tool],
                 app.doc.saved != app.doc.revision ? "*" : "", name ? name + 1 : "Untitled");
    if (app.selection.w)
        snprintf(info, sizeof(info), "%d x %d selected", app.selection.w, app.selection.h);
    else if (inside(r, app.hover_x, app.hover_y))
        snprintf(info, sizeof(info), "X %d  Y %d", (app.hover_x - r.x) * im.w / r.w,
                 (app.hover_y - r.y) * im.h / r.h);
    else
        snprintf(info, sizeof(info), "#%06X  %u%%", app.fg & 0xffffff, (app.fg >> 24) * 100 / 255);
    snprintf(dimension, sizeof(dimension), "%d x %d px", im.w, im.h);
    snprintf(size_label, sizeof(size_label), "%d", app.pen.size);
    snprintf(zoom_label, sizeof(zoom_label), "%d%%", (app.zoom * 100 + SCALE / 2) / SCALE);
}

static void toolbar(ciel_canvas_t *c)
{
    const ciel_gui_theme_t *t = c->theme;
    int w = c->surface_width;
    ciel_canvas_gradient(c, 0, 24, w, 34, t->panel_light, t->panel);
    ciel_canvas_fill(c, 0, 57, w, 1, t->border);
    for (unsigned i = 0; i < sizeof(bar) / sizeof(*bar); i++) {
        int x = bar[i].x;
        if (i == 3 || i == 5)
            ciel_canvas_fill(c, x - 7, 29, 1, 23, t->border);
        if (app.hot == bar[i].id)
            ciel_canvas_button(c, x, 27, 26, 26, NULL, true);
        ciel_canvas_icon(c, bar[i].icon, x + 5, 32, 16);
    }
    if (w >= 480) {
        ciel_canvas_fill(c, 256, 29, 1, 23, t->border);
        ciel_canvas_button(c, 263, 28, 26, 25, "-", false);
        ciel_canvas_fill(c, 289, 28, 43, 25, t->surface);
        ciel_canvas_frame(c, 289, 28, 43, 25, t->border);
        ciel_canvas_text(c, 302, 33, 26, size_label, t->foreground);
        ciel_canvas_button(c, 332, 28, 26, 25, "+", false);
    }
    if (w >= 540) {
        const char *tips[] = {"Round", "Square", "Nib"};
        ciel_canvas_button(c, 363, 28, 64, 25, tips[app.pen.tip], false);
    }
    if (w >= 650)
        ciel_canvas_checkbox(c, 437, 31, 74, "Fill", app.pen.filled, false);
    if (w >= 560) {
        ciel_canvas_button(c, w - 118, 28, 26, 25, "-", false);
        ciel_canvas_text(c, w - 88, 33, 54, zoom_label, t->foreground);
        ciel_canvas_button(c, w - 33, 28, 26, 25, "+", false);
    }
}

static void toolbox(ciel_canvas_t *c)
{
    const ciel_gui_theme_t *t = c->theme;
    int step = tool_step(), bottom = c->surface_height - FOOT;
    ciel_canvas_fill(c, 0, TOP, LEFT, bottom - TOP, t->panel);
    ciel_canvas_fill(c, LEFT - 1, TOP, 1, bottom - TOP, t->border);
    for (int i = 0; i < TOOLS; i++) {
        int x = 5 + i % 2 * 31, y = TOP + 6 + i / 2 * step;
        if (y + step <= c->ty || y >= c->ty + c->height)
            continue;
        bool active = i == (int)app.pen.tool;
        ciel_canvas_button(c, x, y, 30, step - 1, NULL, active || app.hot == TOOL + i);
        if (active)
            ciel_canvas_frame(c, x + 1, y + 1, 28, step - 3, t->accent);
        int size = min(step - 4, 20);
        if (icons)
            ciel_canvas_image(c, x + (30 - size) / 2, y + (step - size) / 2, size, size,
                              icons + i * 400, 20, 20);
        else
            ciel_canvas_text(c, x + 6, y + 3, 18, tool_names[i], t->foreground);
    }
    int y = TOP + 7 * step + 18;
    if (y + 55 > bottom)
        return;
    ciel_canvas_frame(c, 6, y, 59, 48, t->border);
    uint32_t color = app.pen.tool == ERASER ? 0 : app.fg;
    int rad = app.pen.size / 2;
    for (int j = -23; j < 23; j++)
        for (int i = -28; i <= 28; i++) {
            bool ink = app.pen.tip == ROUND ? i * i + j * j <= rad * rad + rad / 2
                                            : abs(i) <= rad && abs(j) <= rad &&
                                                  (app.pen.tip != NIB || abs(i + j) <= rad / 4);
            uint32_t base = color >> 24 == 255 ? 0xffffffff : checker(i + 28, j + 23, 5);
            ciel_canvas_fill(c, 35 + i, y + 24 + j, 1, 1, ink ? over(base, color) : base);
        }
    if (y + 72 < bottom)
        ciel_canvas_text(c, 10, y + 53, 56, "Sample", t->foreground);
}

static void workspace(ciel_canvas_t *c)
{
    rect_t r = paper(), sel = app.selection;
    image_t im = app.doc.image;
    int left = max(c->tx, LEFT), top = max(c->ty, TOP);
    int right = c->tx + c->width, bottom = min(c->ty + c->height, c->surface_height - FOOT);
    uint32_t gray = ciel_color_midpoint(c->theme->muted, c->theme->border);
    ciel_canvas_fill(c, left, top, right - left, bottom - top, gray);
    ciel_canvas_fill(c, r.x + 3, r.y + 3, r.w + 1, r.h + 1, 0x46566c);
    ciel_canvas_frame(c, r.x - 1, r.y - 1, r.w + 2, r.h + 2, 0x37475b);
    for (int y = max(top, r.y); y < min(bottom, r.y + r.h); y++) {
        int sy = (y - r.y) * im.h / r.h;
        for (int x = max(left, r.x); x < min(right, r.x + r.w); x++) {
            int sx = (x - r.x) * im.w / r.w;
            uint32_t v = im.pixels[sy * im.w + sx];
            if (inside(app.cutout, sx, sy))
                v = 0;
            if (app.floating.pixels && inside(sel, sx, sy))
                v = over(v, app.floating.pixels[(sy - sel.y) * sel.w + sx - sel.x]);
            if (v >> 24 != 255)
                v = over(checker(x - r.x, y - r.y, 8), v);
            if (app.grid && app.zoom >= 4 * SCALE &&
                ((x - r.x) * im.w % r.w < im.w || (y - r.y) * im.h % r.h < im.h))
                v = ciel_color_midpoint(v, 0xa7afbe);
            c->tile[(y - c->ty) * c->width + x - c->tx] = v & 0xffffff;
        }
    }
    if (!sel.w)
        return;
    int x0 = r.x + sel.x * r.w / im.w, y0 = r.y + sel.y * r.h / im.h;
    int x1 = r.x + (sel.x + sel.w) * r.w / im.w - 1, y1 = r.y + (sel.y + sel.h) * r.h / im.h - 1;
    for (int x = max(left, x0); x <= min(right - 1, x1); x++) {
        ciel_canvas_fill(c, x, y0, 1, 1, x & 4 ? 0xffffff : 0);
        ciel_canvas_fill(c, x, y1, 1, 1, x & 4 ? 0xffffff : 0);
    }
    for (int y = max(top, y0); y <= min(bottom - 1, y1); y++) {
        ciel_canvas_fill(c, x0, y, 1, 1, y & 4 ? 0xffffff : 0);
        ciel_canvas_fill(c, x1, y, 1, 1, y & 4 ? 0xffffff : 0);
    }
}

ciel_dialog_t dialog(void)
{
    int w = 410, h = 130;
    const char *title = "", *accept = "OK", *cancel = "Cancel";
    switch (app.modal) {
    case MIXER:
        title = "Edit colors";
        w = 444;
        h = 336;
        break;
    case LABEL: title = "Insert text"; break;
    case DIMENSIONS:
        title = app.command == NEW ? "New image" : "Canvas size";
        h = 185;
        break;
    case DISCARD:
        title = "Discard unsaved changes?";
        accept = "Discard";
        break;
    case OVERWRITE:
        title = "Replace existing file?";
        accept = "Replace";
        break;
    case FLATTEN:
        title = "BMP does not support transparency";
        accept = "Continue";
        break;
    case GUIDE:
        title = "Brush - Quick reference";
        w = 486;
        h = 295;
        accept = NULL;
        cancel = "Close";
        break;
    default: break;
    }
    return (ciel_dialog_t){
        {((int)app.ui.width - w) / 2, ((int)app.ui.height - h) / 2, w, h}, title, accept, cancel};
}

ciel_box_t field_box(int index)
{
    ciel_box_t b = dialog().box;
    if (app.modal == LABEL)
        return (ciel_box_t){b.x + 15, b.y + 43, b.width - 30, 27};
    return (ciel_box_t){b.x + 18 + index * 194, b.y + 62, 172, 27};
}

static void modal(ciel_canvas_t *c)
{
    ciel_dialog_t d = dialog();
    ciel_box_t b = d.box;
    int x = b.x + 16, y = b.y + 40;
    uint32_t ink = c->theme->foreground;
    ciel_canvas_dialog(c, d);
    if (app.modal == MIXER) {
        paint_mixer(c, (rect_t){b.x, b.y, b.width, b.height});
    } else if (app.modal == DIMENSIONS || app.modal == LABEL) {
        if (app.modal == DIMENSIONS) {
            ciel_canvas_text(c, x, y, 180, "Width (pixels)", ink);
            ciel_canvas_text(c, x + 194, y, 180, "Height (pixels)", ink);
            if (app.command == NEW)
                ciel_canvas_checkbox(c, x, y + 65, 300, "Transparent background", app.transparent,
                                     false);
            else
                ciel_canvas_text(c, x, y + 65, 380, "Keep top-left; new pixels are transparent.", ink);
        }
        for (int i = 0; i < (app.modal == LABEL ? 1 : 2); i++)
            ciel_canvas_input(c, field_box(i), app.input[i], &app.edit[i], app.field == i);
    } else if (app.modal == GUIDE) {
        static const char *const lines[] = {"Left / right button: primary / secondary color.",
                                            "Click the overlapping colors to swap them (X).",
                                            "Checkerboard or alpha 0: draw transparent pixels.",
                                            "Click + to store a color. Right-click to replace.",
                                            "B brush   P pencil   E eraser   F fill   I picker",
                                            "[ ] stroke size   Wheel zoom   H pan   G grid",
                                            "Drag a selection, then Ctrl+C / X / V to paste.",
                                            "Paste also accepts image files copied in Files.",
                                            "Enter places a floating image. Esc cancels.",
                                            "Save as .png or .webp to preserve transparency."};
        for (int i = 0; i < 10; i++)
            ciel_canvas_text(c, x, y + 20 * i, b.width - 32, lines[i], ink);
    } else {
        const char *message = app.modal == DISCARD   ? "Changes since the last save will be lost."
                              : app.modal == FLATTEN ? "Transparent pixels will appear on white."
                                                     : app.target;
        int skip = max(0, (int)strlen(message) - (b.width - 32) / 8);
        ciel_canvas_text(c, x, y, b.width - 32, message + skip, ink);
    }
}

void paint_window(ciel_widget_view_t *v, ciel_canvas_t *c, void *ctx)
{
    (void)v;
    (void)ctx;
    int w = c->surface_width, h = c->surface_height;
    if (c->ty < h - FOOT && c->ty + c->height > TOP)
        workspace(c);
    if (c->tx < LEFT && c->ty + c->height > TOP)
        toolbox(c);
    if (c->ty < TOP)
        toolbar(c);
    if (c->ty + c->height > h - FOOT)
        paint_palette(c);
    if (c->ty + c->height > h - 24) {
        const ciel_gui_theme_t *t = c->theme;
        ciel_canvas_gradient(c, 0, h - 24, w, 24, t->background, t->panel);
        ciel_canvas_fill(c, 0, h - 24, w, 1, t->border);
        ciel_canvas_text(c, 9, h - 19, w > 480 ? w - 316 : w - 17, status, t->foreground);
        if (w > 480) {
            ciel_canvas_fill(c, w - 302, h - 21, 1, 18, t->border);
            ciel_canvas_text(c, w - 293, h - 19, 153, info, t->foreground);
            ciel_canvas_fill(c, w - 135, h - 21, 1, 18, t->border);
            ciel_canvas_text(c, w - 124, h - 19, 110, dimension, t->foreground);
        }
    }
    if (app.modal != NONE && app.modal != PICKING)
        modal(c);
}
