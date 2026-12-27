#include <ciel/file_dialog.h>
#include <ciel/media.h>
#include <ciel/string.h>
#include <ciel/widgets.h>

static ciel_widget_view_t ui;
static uint32_t pixels[CIEL_GUI_IMAGE_WIDTH * CIEL_GUI_IMAGE_HEIGHT];
static unsigned image_width, image_height;
static const char *error;
static ciel_file_portal_t picker;
static char path[CIEL_PATH_MAX];
static bool sample;
enum { OPEN = 1, RELOAD };
static const ciel_tool_t tools[] = {{"Open", "folder"}, {"Reload", "refresh"}};
static ciel_draw_command_t commands[2];
static ciel_display_list_t toolbar = {commands, 0, 2};

static int read_file(void *context, void *buffer, unsigned length)
{
    return ciel_read(*(int *)context, buffer, length);
}

static void load_image(const char *name)
{
    int fd = ciel_open(name);
    if (fd < 0) {
        error = ciel_strerror(fd);
        return;
    }
    /* A truncated BMP can fail after writing rows. Back up only the
     * displayed pixels, never the file or the scaled window surface. */
    unsigned bytes = image_width * image_height * sizeof(*pixels);
    void *previous = ciel_resize_arena(bytes);
    if (bytes && !previous) {
        ciel_close(fd);
        error = "Not enough memory to switch images";
        return;
    }
    if (bytes)
        memcpy(previous, pixels, bytes);
    unsigned width, height;
    int result = ciel_image_decode(read_file, &fd, pixels,
                                  CIEL_GUI_IMAGE_WIDTH * CIEL_GUI_IMAGE_HEIGHT,
                                  &width, &height);
    if (!result)
        ciel_preview_put(fd, pixels, width, height);
    ciel_close(fd);
    if (result < 0) {
        if (bytes)
            memcpy(pixels, previous, bytes);
        error = "Invalid or unsupported image (max 320 x 192)";
    } else {
        error = NULL;
        image_width = width;
        image_height = height;
        if (name != path) {
            ciel_strlcpy(path, name, sizeof(path));
            sample = false;
        }
    }
    if (bytes)
        ciel_resize_arena(0);
}

static void action(ciel_widget_view_t *view, unsigned id, void *context)
{
    (void)context;
    if (id == RELOAD)
        load_image(path);
    else if (id == OPEN) {
        if (ciel_portal_beside(&picker, CIEL_FILE_OPEN, sample ? NULL : path,
                               CIEL_PATH_PICTURES, "bmp,png,jpg,jpeg,webp"))
            error = "Cannot browse folders";
    }
    view->dirty = true;
}

static void draw_image(ciel_canvas_t *canvas, int w, int h)
{
    int max_w = w - 32, max_h = h - 28 - 22 - 20;
    int draw_w = max_w;
    int draw_h = (int)(image_height * (unsigned)max_w / image_width);
    if (draw_h > max_h) {
        draw_h = max_h;
        draw_w = (int)(image_width * (unsigned)max_h / image_height);
    }
    int x = 16 + (max_w - draw_w) / 2;
    int y = 36 + (max_h - draw_h) / 2;
    int first_x = x + (canvas->tx > x ? (canvas->tx - x) / 16 * 16 : 0);
    int first_y = y + (canvas->ty > y ? (canvas->ty - y) / 16 * 16 : 0);
    for (int py = first_y; py < y + draw_h && py < canvas->ty + canvas->height; py += 16)
        for (int px = first_x; px < x + draw_w && px < canvas->tx + canvas->width; px += 16)
            ciel_canvas_fill(canvas, px, py,
                              (x + draw_w - px < 16 ? x + draw_w - px : 16),
                              (y + draw_h - py < 16 ? y + draw_h - py : 16),
                              ((px / 16 + py / 16) & 1) ?
                              0x9a9aa2u : 0xe1e1e5u);
    ciel_canvas_frame(canvas, x - 1, y - 1, draw_w + 2, draw_h + 2,
                       canvas->theme->muted);
    ciel_canvas_image(canvas, x, y, draw_w, draw_h, pixels,
                       image_width, image_height);
}

static void paint(ciel_widget_view_t *view, ciel_canvas_t *canvas, void *context)
{
    (void)context;
    int w = view->width, h = view->height;
    ciel_canvas_fill(canvas, 0, 0, w, h, view->theme.terminal_bg);
    if (canvas->ty < 28) {
        ciel_canvas_fill(canvas, 0, 0, w, 28, view->theme.panel);
        ciel_canvas_replay(canvas, &toolbar);
        const char *name = path;
        for (const char *p = path; *p; p++)
            if (*p == '/')
                name = p + 1;
        ciel_canvas_text(canvas, 154, 6, w - 164, name, view->theme.foreground);
    }
    if (image_width && image_height)
        draw_image(canvas, w, h);
    if (error)
        ciel_canvas_text(canvas, 10, h - 21, w - 20, error, 0xffb9a8u);
    else if (canvas->ty + canvas->height > h - 22) {
        char dimensions[40], number[11];
        ciel_u32(dimensions, image_width);
        ciel_strlcpy(dimensions + strlen(dimensions), " x ",
                      sizeof(dimensions) - strlen(dimensions));
        ciel_u32(number, image_height);
        ciel_strlcpy(dimensions + strlen(dimensions), number,
                      sizeof(dimensions) - strlen(dimensions));
        ciel_canvas_text(canvas, 10, h - 21, 88, dimensions, view->theme.terminal_text);
        if (w >= 248)
            ciel_canvas_text(canvas, w - 120, h - 21, 108, "Fit to window", view->theme.panel);
    }
}

int main(int argc, char **argv)
{
    sample = argc == 1;
    if (ciel_path(argc > 1 ? CIEL_PATH_CWD : CIEL_APP_BUNDLE,
                  argc > 1 ? argv[1] : "assets/demo.bmp", path, sizeof(path)) < 0)
        return 1;
    bool roomy = ciel_widget_roomy();
    if (ciel_widget_open(&ui, "Image Viewer",
                          roomy ? 640 : 380, roomy ? 430 : 300) < 0)
        return 1;
    if (ciel_gui_blit(ui.handle, (const uint32_t *)0x00100000u, 2, 2) != -1 ||
        ciel_gui_blit(ui.handle, pixels, CIEL_GUI_IMAGE_WIDTH + 1, 1) != -1)
        return 2;
    load_image(path);
    ciel_toolbar_layout(&toolbar, tools, 2, ui.width, false);
    ciel_gui_hover(ui.handle, CIEL_GUI_SURFACE_MAX_HEIGHT);
    ui.on_paint = paint;
    ui.on_action = action;
    ciel_gui_event_t event;
    while (ciel_widget_pump(&ui, &event) == 1 && event.type != CIEL_GUI_CLOSE) {
        if (picker.pid) {
            int choice = ciel_portal_poll(&picker);
            if (event.type == CIEL_GUI_RESIZE || choice != CIEL_DIALOG_WAIT)
                ui.dirty = true;
            if (choice == CIEL_DIALOG_ACCEPT) {
                char name[CIEL_PATH_MAX];
                if (!ciel_portal_result(&picker, 0, name, sizeof(name)))
                    load_image(name);
            } else if (choice < 0)
                error = "File dialog failed";
            continue;
        }
        if (ciel_widget_event(&ui, &event))
            continue;
        if (event.type == CIEL_GUI_KEY) {
            if (event.code == CIEL_KEY_ESCAPE)
                break;
            if (event.code == CIEL_KEY_F5)
                action(&ui, RELOAD, NULL);
            else if ((event.mods & CIEL_MOD_CTRL) && (event.ch | 32u) == 'o')
                action(&ui, OPEN, NULL);
        } else if (event.type == CIEL_GUI_MOUSE && (event.code & CIEL_GUI_MOUSE_RIGHT)) {
            static const ciel_popup_item_t items[] = {
                {"Open...   Ctrl+O", "folder", OPEN}, {"Reload        F5", "refresh", RELOAD}
            };
            ciel_widget_popup(&ui, event.x, event.y, items, 2);
        } else if (event.type == CIEL_GUI_MOUSE && (event.code & CIEL_GUI_MOUSE_LEFT)) {
            int tool = ciel_toolbar_at(&toolbar, event.x, event.y);
            if (tool >= 0)
                action(&ui, tool + 1, NULL);
        }
    }
    ciel_widget_close(&ui);
    return 0;
}
