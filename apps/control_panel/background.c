#include "background.h"
#include <ciel/file_dialog.h>
#include <ciel/media.h>
#include <ciel/string.h>

static ciel_file_portal_t picker;
static ciel_wallpaper_t *image;
static bool pending;
static const char *error;
static char source[CIEL_PATH_MAX];

static unsigned storage(unsigned width, unsigned height)
{
    return sizeof(*image) + width * height * sizeof(uint32_t);
}

void background_load(void)
{
    char path[CIEL_PATH_MAX];
    if (ciel_path(CIEL_PATH_USER_CONFIG, CIEL_WALLPAPER_FILE, path, sizeof(path)))
        return;
    int fd = ciel_open(path);
    if (fd < 0)
        return;
    ciel_wallpaper_t header;
    if (ciel_read(fd, &header, sizeof(header)) == sizeof(header) &&
        header.width && header.width <= CIEL_GUI_IMAGE_WIDTH &&
        header.height && header.height <= CIEL_GUI_IMAGE_HEIGHT) {
        unsigned bytes = storage(header.width, header.height);
        image = ciel_resize_arena(bytes);
        if (image) {
            *image = header;
            image->name[sizeof(image->name) - 1] = 0;
            unsigned offset = sizeof(header);
            while (offset < bytes) {
                int n = ciel_read(fd, (char *)image + offset, bytes - offset);
                if (n <= 0) {
                    image = NULL;
                    break;
                }
                offset += n;
            }
        }
    }
    ciel_close(fd);
}

static void choose(int *mode)
{
    char path[CIEL_PATH_MAX];
    if (ciel_portal_result(&picker, 0, path, sizeof(path)))
        return;
    int fd = ciel_open(path);
    if (fd < 0) {
        error = ciel_strerror(fd);
        return;
    }
    ciel_wallpaper_t *next = ciel_resize_arena(storage(CIEL_GUI_IMAGE_WIDTH, CIEL_GUI_IMAGE_HEIGHT));
    if (!next) {
        error = "Not enough memory for this picture.";
        ciel_close(fd);
        return;
    }
    unsigned w, h;
    int r = ciel_image_fit(fd, next->pixels, CIEL_GUI_IMAGE_WIDTH, CIEL_GUI_IMAGE_HEIGHT, &w, &h);
    ciel_close(fd);
    if (r) {
        image = NULL;
        pending = false;
        background_load();
        if (!image && *mode == CIEL_WALLPAPER_PICTURE)
            *mode = CIEL_WALLPAPER_DEFAULT;
        error = "Unsupported image. Try a baseline JPEG.";
        return;
    }
    next->width = w;
    next->height = h;
    const char *name = path;
    for (const char *p = path; *p; p++)
        if (*p == '/')
            name = p + 1;
    memset(next->name, 0, sizeof(next->name));
    ciel_strlcpy(next->name, name, sizeof(next->name));
    ciel_strlcpy(source, path, sizeof(source));
    for (unsigned i = 0; i < w * h; i++)
        next->pixels[i] |= 0xff000000u;
    image = next;
    pending = true;
    *mode = CIEL_WALLPAPER_PICTURE;
}

static void sample(ciel_canvas_t *c, int x, int y, int w, int h, unsigned mode)
{
    if (w <= 0 || h <= 0 || c->ty >= y + h || c->ty + c->height <= y)
        return;
    if (mode == CIEL_WALLPAPER_PICTURE && image) {
        int iw = image->width, ih = image->height;
        int dw = iw * h >= ih * w ? iw * h / ih : w;
        int dh = iw * h >= ih * w ? h : ih * w / iw;
        ciel_canvas_t area = *c;
        int left = c->tx < x ? x : c->tx, top = c->ty < y ? y : c->ty;
        int right = c->tx + c->width, bottom = c->ty + c->height;
        if (left >= x + w || left >= right || top >= bottom)
            return;
        /* Canvas tiles use their own width as the stride. Clip by row. */
        for (int row = top; row < bottom && row < y + h; row++) {
            area.tile = c->tile + (row - c->ty) * c->width + left - c->tx;
            area.tx = left;
            area.ty = row;
            area.width = (right < x + w ? right : x + w) - left;
            area.height = 1;
            ciel_canvas_image(&area, x + (w - dw) / 2, y + (h - dh) / 2, dw, dh,
                              image->pixels, iw, ih);
        }
    } else if (mode == CIEL_WALLPAPER_SOLID)
        ciel_canvas_fill(c, x, y, w, h, 0x243552);
    else if (mode == CIEL_WALLPAPER_GRADIENT)
        ciel_canvas_gradient(c, x, y, w, h, 0x482f70, 0x161b30);
    else {
        ciel_canvas_gradient(c, x, y, w, h, 0x102c70, 0x699ce2);
        for (int i = 0; i < w; i++) {
            int q = i * 100 / w - 40;
            int line = y + h * (8500 - q * q / 2) / 10000;
            ciel_canvas_fill(c, x + i, line, 1, 1, 0xd2e8ff);
        }
        if (h > 70)
            ciel_canvas_text(c, x + w - 46, y + h - 22, 40, "Ciel", 0xffffff);
    }
}

void background_paint(ciel_canvas_t *c, int w, int h, unsigned mode)
{
    const ciel_gui_theme_t *t = c->theme;
    static const char *const names[] = {"Ciel", "Midnight", "Dusk", "Picture"};
    int ph = h - 242, pw = ph * 4 / 3;
    if (pw > w - 64)
        pw = w - 64;
    int x = (w - pw) / 2;
    ciel_canvas_fill(c, 22, 50, w - 44, ph + 20, t->background);
    ciel_canvas_frame(c, 22, 50, w - 44, ph + 20, t->border);
    ciel_canvas_frame(c, x - 1, 59, pw + 2, ph + 2, t->foreground);
    sample(c, x, 60, pw, ph, mode);
    int y = h - 161, step = (w - 36) / 4;
    for (unsigned i = 0; i < 4; i++) {
        int left = 22 + step * i, box = step - 8, text = strlen(names[i]) * 8;
        ciel_canvas_fill(c, left, y, box, 51, mode == i ? t->accent : t->surface);
        ciel_canvas_frame(c, left, y, box, 51, mode == i ? t->accent : t->border);
        if (i == CIEL_WALLPAPER_PICTURE && !image)
            ciel_canvas_icon(c, "folder", left + box / 2 - 8, y + 8, 16);
        else
            sample(c, left + 5, y + 5, box - 10, 22, i);
        ciel_canvas_text(c, left + (box - text) / 2, y + 30, box, names[i],
                         mode == i ? t->accent_text : t->foreground);
    }
    ciel_canvas_button(c, w - 130, h - 103, 108, 27, "Browse...", false);
    const char *label = mode == CIEL_WALLPAPER_PICTURE && image ? image->name : "Choose a picture from Files";
    ciel_canvas_text(c, 22, h - 97, w - 158, error ? error : label, error ? t->danger : t->foreground);
}

bool background_event(ciel_gui_event_t e, int w, int h, int *mode)
{
    if (picker.pid) {
        int choice = ciel_portal_poll(&picker);
        if (choice == CIEL_DIALOG_ACCEPT)
            choose(mode);
        else if (choice < 0)
            error = "Cannot open the selected file.";
        return true;
    }
    int item = -1;
    if (e.type == CIEL_GUI_MOUSE && e.code == CIEL_GUI_MOUSE_LEFT) {
        int step = (w - 36) / 4, x = e.x - 22;
        if (e.y >= h - 161 && e.y < h - 110 && x >= 0 && x < 4 * step && x % step < step - 8)
            item = x / step;
        if (e.y >= h - 103 && e.y < h - 76 && e.x >= w - 130 && e.x < w - 22)
            item = 4;
    } else if (e.type == CIEL_GUI_KEY) {
        if (e.code == CIEL_KEY_RIGHT || e.code == CIEL_KEY_LEFT)
            item = (*mode + (e.code == CIEL_KEY_RIGHT ? 1 : 3)) % 4;
        if ((e.mods & CIEL_MOD_CTRL) && (e.ch | 32) == 'o')
            item = 4;
    }
    if (item < 0)
        return false;
    error = NULL;
    if (item == 4 || (item == CIEL_WALLPAPER_PICTURE && !image)) {
        if (ciel_portal_beside(&picker, CIEL_FILE_OPEN, source, CIEL_PATH_PICTURES,
                               "jpg,jpeg,bmp,png,webp"))
            error = "Cannot open Files.";
    } else
        *mode = item;
    return true;
}

bool background_changed(int mode)
{
    return pending && mode == CIEL_WALLPAPER_PICTURE;
}

int background_apply(int mode)
{
    if (!background_changed(mode))
        return ciel_ioctl(0, CIEL_IOCTL_WALLPAPER, mode);
    int r = ciel_ioctl(0, CIEL_IOCTL_WALLPAPER_IMAGE, (uintptr_t)image);
    if (!r)
        pending = false;
    return r;
}

void background_close(void)
{
    if (picker.pid)
        ciel_portal_cancel(&picker);
}
