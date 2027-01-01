#include "picture.h"
#include <ciel/file_dialog.h>
#include <stdio.h>
#include <string.h>

enum { OPEN = 1, RELOAD, PREVIOUS, NEXT, EDIT, COPY, FIT, ACTUAL, SMALLER, LARGER, CHECKER, CLOSE };
enum { BAR = CIEL_MENU_HEIGHT, TOP = BAR + 32, FOOT = 24, MARGIN = 12 };
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define ITEM(label, id) {label, id, false, false}
static ciel_menu_item_t files[] = {
    ITEM("Open...      Ctrl+O", OPEN), ITEM("Reload           F5", RELOAD),
    ITEM("Close           Esc", CLOSE)
};
static ciel_menu_item_t editing[] = {
    ITEM("Copy file       Ctrl+C", COPY), ITEM("Edit in Brush   Ctrl+E", EDIT)
};
static ciel_menu_item_t views[] = {
    ITEM("Fit to window     0", FIT), ITEM("Actual size       1", ACTUAL),
    ITEM("Zoom in           +", LARGER), ITEM("Zoom out          -", SMALLER),
    ITEM("Transparency grid", CHECKER)
};
static ciel_menu_item_t navigation[] = {
    ITEM("Previous image   Left", PREVIOUS), ITEM("Next image      Right", NEXT)
};
static const ciel_menu_t menus[] = {
    CIEL_MENU("File", files), CIEL_MENU("Edit", editing),
    CIEL_MENU("View", views), CIEL_MENU("Go", navigation)
};

static ciel_widget_view_t ui;
static ciel_file_portal_t picker;
static picture_t picture;
static const char *notice;
static bool closing, dragging, fit = true, checker = true;
static int pan_x, pan_y, drag_x, drag_y, zoom;
static const int levels[] = {1, 2, 5, 10, 25, 50, 75, 100, 125, 150, 200, 300, 400, 600, 800, 1200, 1600};
static ciel_tool_t tools[] = {
    {"Open", "folder_open"}, {NULL, "refresh"}, {NULL, "back"}, {NULL, "forward"},
    {"Edit in Brush", "editor"}
};
static char brush_icon[CIEL_ICON_KEY_MAX];
static ciel_draw_command_t commands[COUNT(tools)];
static ciel_display_list_t toolbar = {commands, 0, COUNT(commands)};
static ciel_box_t image;
static char percent[12], dimensions[40];

static int min(int a, int b) { return a < b ? a : b; }
static int max(int a, int b) { return a > b ? a : b; }

static void opened(const char *error)
{
    notice = error;
    if (!error) {
        pan_x = pan_y = 0;
        fit = true;
    }
    ui.dirty = true;
}

static void position(void)
{
    int w = picture.width, h = picture.height;
    int avail_w = max(1, (int)ui.width - 2 * MARGIN);
    int avail_h = max(1, (int)ui.height - TOP - FOOT - 2 * MARGIN);
    if (fit) {
        if (w * avail_h > h * avail_w) {
            w = min(avail_w, w * 16);
            h = w * h / (int)picture.width;
            zoom = max(1, (w * 100 + picture.width / 2) / picture.width);
        } else {
            h = min(avail_h, h * 16);
            w = h * w / (int)picture.height;
            zoom = max(1, (h * 100 + picture.height / 2) / picture.height);
        }
        pan_x = pan_y = 0;
    } else {
        w = w * zoom / 100;
        h = h * zoom / 100;
    }
    w = max(1, w);
    h = max(1, h);
    int dx = (avail_w - w) / 2, dy = (avail_h - h) / 2;
    pan_x = w <= avail_w ? 0 : min(-dx, max(avail_w - w - dx, pan_x));
    pan_y = h <= avail_h ? 0 : min(-dy, max(avail_h - h - dy, pan_y));
    image = (ciel_box_t){MARGIN + dx + pan_x, TOP + MARGIN + dy + pan_y, w, h};
}

static void scale(int id, int x, int y)
{
    if (!picture.pixels)
        return;
    position();
    int next = zoom;
    if (id == ACTUAL)
        next = 100;
    else if (id == LARGER) {
        for (unsigned i = 0; i < COUNT(levels); i++)
            if (levels[i] > zoom) {
                next = levels[i];
                break;
            }
    } else if (id == SMALLER) {
        for (unsigned i = 0; i < COUNT(levels); i++)
            if (levels[i] < zoom)
                next = levels[i];
    }
    if (id != ACTUAL && id != FIT && next == zoom)
        return;
    fit = id == FIT;
    if (!fit) {
        /* Keep the same source pixel under the pointer while zooming. */
        int w = max(1, (int)picture.width * next / 100);
        int h = max(1, (int)picture.height * next / 100);
        int center_x = MARGIN + ((int)ui.width - 2 * MARGIN - w) / 2;
        int center_y = TOP + MARGIN + ((int)ui.height - TOP - FOOT - 2 * MARGIN - h) / 2;
        pan_x = x - (int)((int64_t)(x - image.x) * w / image.width) - center_x;
        pan_y = y - (int)((int64_t)(y - image.y) * h / image.height) - center_y;
        zoom = next;
    }
    position();
    notice = NULL;
    ui.dirty = true;
}

static void action(ciel_widget_view_t *view, unsigned id, void *context)
{
    (void)context;
    notice = NULL;
    dragging = false;
    view->dirty = true;
    switch (id) {
    case OPEN:
        if (ciel_portal_beside(&picker, CIEL_FILE_OPEN, picture.path,
                               CIEL_PATH_PICTURES, "bmp,png,jpg,jpeg,webp"))
            notice = "Cannot browse folders";
        break;
    case RELOAD:
        if (*picture.path)
            opened(picture_open(&picture, picture.path));
        break;
    case PREVIOUS:
    case NEXT:
        if (picture.pixels)
            opened(picture_step(&picture, id == NEXT));
        break;
    case COPY:
        if (picture.pixels) {
            int rc = ciel_clipboard_set(picture.path, strlen(picture.path) + 1, CIEL_CLIPBOARD_FILE_COPY);
            notice = rc ? "Cannot copy file" : "File copied";
        }
        break;
    case EDIT:
        if (picture.pixels) {
            int rc = ciel_open_with(picture.path, "org.ciel.brush");
            if (rc < 0)
                notice = ciel_launch_error(rc);
        }
        break;
    case FIT:
    case ACTUAL:
    case SMALLER:
    case LARGER:
        scale(id, view->width / 2, (TOP + view->height - FOOT) / 2);
        break;
    case CHECKER: checker = !checker; break;
    case CLOSE: closing = true; break;
    }
}

static void prepare(ciel_widget_view_t *view, void *context)
{
    (void)context;
    int w = view->width;
    int space = w >= 330 ? w - 190 : w;
    unsigned count = picture.pixels ? COUNT(tools) : *picture.path ? 2 : 1;
    ciel_toolbar_layout(&toolbar, tools, count, space, picture.pixels && space < 288);
    for (unsigned i = 0; i < toolbar.count; i++)
        commands[i].y += BAR + 2;
    if (picture.pixels) {
        position();
        snprintf(percent, sizeof(percent), "%d%%", zoom);
        snprintf(dimensions, sizeof(dimensions), "%s%u x %u px", picture.preview ? "Preview: " : "",
                 picture.width, picture.height);
    }
    files[1].disabled = !*picture.path;
    navigation[0].disabled = navigation[1].disabled = !picture.pixels;
    editing[0].disabled = editing[1].disabled = !picture.pixels;
    for (int i = 0; i < 4; i++)
        views[i].disabled = !picture.pixels;
    views[0].checked = fit;
    views[1].checked = !fit && zoom == 100;
    views[1].label = picture.preview ? "Preview size      1" : "Actual size       1";
    views[2].disabled |= zoom >= levels[COUNT(levels) - 1];
    views[3].disabled |= zoom <= levels[0];
    views[4].checked = checker;
}

static void paint_picture(ciel_canvas_t *c)
{
    int x = image.x, y = image.y, w = image.width, h = image.height;
    ciel_canvas_fill(c, x + 3, y + 3, w, h, c->theme->terminal_bg);
    ciel_canvas_frame(c, x - 1, y - 1, w + 2, h + 2, c->theme->muted);
    ciel_canvas_fill(c, x, y, w, h, 0xffffff);
    if (checker) {
        int left = max(0, c->tx - x) / 10, top = max(0, c->ty - y) / 10;
        for (int j = top; j * 10 < h && y + j * 10 < c->ty + c->height; j++)
            for (int i = left; i * 10 < w && x + i * 10 < c->tx + c->width; i++)
                if ((i + j) & 1)
                    ciel_canvas_fill(c, x + i * 10, y + j * 10, min(10, w - i * 10),
                                     min(10, h - j * 10), 0xcbd2dd);
    }
    ciel_canvas_image(c, x, y, w, h, picture.pixels, picture.width, picture.height);
}

static void paint(ciel_widget_view_t *view, ciel_canvas_t *c, void *context)
{
    (void)context;
    const ciel_gui_theme_t *t = c->theme;
    int w = view->width, bottom = (int)view->height - FOOT;
    ciel_canvas_fill(c, 0, TOP, w, bottom - TOP, ciel_color_midpoint(t->terminal_bg, t->muted));
    if (picture.pixels)
        paint_picture(c);
    else {
        ciel_canvas_icon(c, "image", w / 2 - 16, (TOP + bottom) / 2 - 36, 32);
        ciel_canvas_text(c, w / 2 - 84, (TOP + bottom) / 2 + 8, w, "Open or drop an image", 0xffffff);
    }
    if (c->ty < TOP) {
        ciel_canvas_gradient(c, 0, BAR, w, TOP - BAR, t->panel_light, t->panel);
        ciel_canvas_replay(c, &toolbar);
        if (w >= 330 && picture.pixels) {
            ciel_canvas_button(c, w - 185, BAR + 4, 26, 24, "-", false);
            ciel_canvas_button(c, w - 159, BAR + 4, 62, 24, percent, !fit && zoom == 100);
            ciel_canvas_button(c, w - 97, BAR + 4, 26, 24, "+", false);
            ciel_canvas_button(c, w - 65, BAR + 4, 60, 24, "Fit", fit);
        }
        ciel_canvas_fill(c, 0, TOP - 1, w, 1, t->border);
    }
    if (c->ty + c->height > bottom) {
        ciel_canvas_gradient(c, 0, bottom, w, FOOT, t->background, t->panel);
        ciel_canvas_fill(c, 0, bottom, w, 1, t->border);
        int split = w;
        if (picture.pixels && w >= 320 && !notice) {
            split -= (int)font_measure(c->font, dimensions, 64) + 34;
            ciel_canvas_fill(c, split, bottom + 4, 1, 16, t->border);
            ciel_canvas_text(c, split + 10, bottom + 5, w - split - 10, dimensions, t->foreground);
        }
        ciel_canvas_text(c, 9, bottom + 5, split - 18, notice ? notice : picture_name(&picture),
                         t->foreground);
    }
}

static void keyboard(const ciel_gui_event_t *e)
{
    unsigned key = e->ch | 32;
    if (e->code == CIEL_KEY_ESCAPE)
        closing = true;
    else if (e->code == CIEL_KEY_F5)
        action(&ui, RELOAD, NULL);
    else if (e->code == CIEL_KEY_LEFT || e->code == CIEL_KEY_RIGHT)
        action(&ui, e->code == CIEL_KEY_LEFT ? PREVIOUS : NEXT, NULL);
    else if ((e->mods & CIEL_MOD_CTRL) && (key == 'o' || key == 'c' || key == 'e'))
        action(&ui, key == 'o' ? OPEN : key == 'c' ? COPY : EDIT, NULL);
    else if (key == '0' || key == '1')
        action(&ui, key == '0' ? FIT : ACTUAL, NULL);
    else if (key == '+' || key == '=' || key == '-')
        action(&ui, key == '-' ? SMALLER : LARGER, NULL);
}

static void mouse(const ciel_gui_event_t *e)
{
    int x = e->x, y = e->y;
    if (dragging) {
        pan_x = x - drag_x;
        pan_y = y - drag_y;
        dragging = e->mods & CIEL_GUI_MOUSE_LEFT;
        ui.dirty = true;
    } else if (e->code & CIEL_GUI_MOUSE_RIGHT) {
        static const ciel_popup_item_t items[] = {
            {"Open...        Ctrl+O", "folder", OPEN}, {"Reload             F5", "refresh", RELOAD},
            {"Fit to window       0", "display", FIT}, {"100%                1", "search", ACTUAL},
            {"Copy file      Ctrl+C", "copy", COPY}, {"Edit in Brush  Ctrl+E", brush_icon, EDIT}
        };
        ciel_widget_popup(&ui, x, y, items, picture.pixels ? COUNT(items) : *picture.path ? 2 : 1);
    } else if (y >= TOP && y < (int)ui.height - FOOT && picture.pixels) {
        if (e->ch)
            scale((int)e->ch > 0 ? LARGER : SMALLER, x, y);
        else if ((e->code & CIEL_GUI_MOUSE_LEFT) && !fit &&
                 (image.width > (int)ui.width - 2 * MARGIN ||
                  image.height > (int)ui.height - TOP - FOOT - 2 * MARGIN)) {
            dragging = true;
            drag_x = x - pan_x;
            drag_y = y - pan_y;
        }
    } else if (e->code & CIEL_GUI_MOUSE_LEFT) {
        int tool = ciel_toolbar_at(&toolbar, x, y);
        if (tool >= 0)
            action(&ui, OPEN + tool, NULL);
        else if (ui.width >= 330 && y >= BAR + 4 && y < TOP - 4) {
            int right = (int)ui.width - x;
            if (right > 71 && right <= 185)
                action(&ui, right > 159 ? SMALLER : right > 97 ? ACTUAL : LARGER, NULL);
            else if (right > 5 && right <= 65)
                action(&ui, FIT, NULL);
        }
    }
}

int main(int argc, char **argv)
{
    if (argc > 1 && ciel_path(CIEL_PATH_CWD, argv[1], picture.path, sizeof(picture.path)) < 0)
        return 1;
    bool roomy = ciel_widget_roomy();
    if (ciel_widget_open(&ui, "Image Viewer", roomy ? 660 : 554, roomy ? 492 : 416) < 0)
        return 1;
    ciel_app_info_t brush;
    strlcpy(brush_icon, ciel_app_info("org.ciel.brush", &brush) ? "editor" : brush.icon,
            sizeof(brush_icon));
    tools[4].icon = brush_icon;
    ui.on_prepare = prepare;
    ui.on_paint = paint;
    ui.on_action = action;
    ciel_widget_menus(&ui, menus, COUNT(menus));
    ciel_gui_hover(ui.handle, CIEL_GUI_SURFACE_MAX_HEIGHT);
    ciel_gui_drop_target(ui.handle, CIEL_DROP_FILES);
    if (*picture.path)
        opened(picture_open(&picture, picture.path));
    ciel_gui_event_t event;
    while (!closing && ciel_widget_pump(&ui, &event) == 1 && event.type != CIEL_GUI_CLOSE) {
        if (event.type == CIEL_GUI_BLUR || event.type == CIEL_GUI_RESIZE)
            dragging = false;
        if (picker.pid) {
            int choice = ciel_portal_poll(&picker);
            if (event.type == CIEL_GUI_RESIZE || choice != CIEL_DIALOG_WAIT)
                ui.dirty = true;
            if (choice == CIEL_DIALOG_ACCEPT) {
                char name[CIEL_PATH_MAX];
                if (!ciel_portal_result(&picker, 0, name, sizeof(name)))
                    opened(picture_open(&picture, name));
            } else if (choice < 0)
                notice = "File dialog failed";
        } else if (!ciel_widget_event(&ui, &event)) {
            if (event.type == CIEL_GUI_KEY)
                keyboard(&event);
            else if (event.type == CIEL_GUI_MOUSE && ui.menu.open < 0)
                mouse(&event);
            else if (event.type == CIEL_GUI_DROP) {
                char paths[CIEL_DROP_MAX];
                if (ciel_gui_drop_read(ui.handle, event.code, paths, sizeof(paths)) > 0)
                    opened(picture_open(&picture, paths));
            }
        }
    }
    if (picker.pid)
        ciel_portal_cancel(&picker);
    ciel_widget_close(&ui);
    return 0;
}
