#include "background.h"
#include <ciel/file_dialog.h>
#include <ciel/media.h>
#include <ciel/string.h>

static ciel_file_portal_t picker;
static ciel_wallpaper_t *pending;
static char saved_name[CIEL_NAME_MAX];
static const char *error;
static char source[CIEL_PATH_MAX];

static unsigned storage(unsigned width, unsigned height)
{
    return sizeof(ciel_wallpaper_t) + width * height * sizeof(uint32_t);
}

void background_load(void)
{
    char path[CIEL_PATH_MAX];
    if (ciel_path(CIEL_PATH_USER_CONFIG, CIEL_WALLPAPER_FILE, path, sizeof(path)))
        return;
    int fd = ciel_open(path);
    if (fd < 0)
        return;
    /* Only the filename is shown. Leave the saved pixels on disk. */
    ciel_wallpaper_t header;
    uint64_t size;
    if (ciel_read(fd, &header, sizeof(header)) == sizeof(header) &&
        header.width && header.width <= CIEL_GUI_IMAGE_WIDTH &&
        header.height && header.height <= CIEL_GUI_IMAGE_HEIGHT &&
        !ciel_file_size(fd, &size) && size == storage(header.width, header.height)) {
        header.name[sizeof(header.name) - 1] = 0;
        ciel_strlcpy(saved_name, header.name, sizeof(saved_name));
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
        pending = NULL;
        ciel_resize_arena(0);
        if (!*saved_name && *mode == CIEL_WALLPAPER_PICTURE)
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
    pending = next;
    *mode = CIEL_WALLPAPER_PICTURE;
}

static ciel_radios_t option(int w, int h, int index)
{
    int step = (h - 210) / (int)CIEL_WALLPAPER_COUNT;
    if (step < 24) step = 24;
    return (ciel_radios_t){{32, 74 + step * index, w - 64, step}, 1, 0};
}

void background_paint(ciel_canvas_t *c, int w, int h, unsigned mode, int ux_flags)
{
    const ciel_gui_theme_t *t = c->theme;
    static const char *const names[CIEL_WALLPAPER_COUNT] = {
        "Follow theme (default)", "Solid color", "Gradient", "Picture",
        "Aurora (procedural)", "Horizon (procedural)"
    };
    static const char *const fit_names[4] = {"Fill", "Fit", "Center", "Tile"};
    ciel_canvas_text(c, 22, 51, w - 44, "Desktop background", t->foreground);
    ciel_canvas_fill(c, 22, 72, w - 44, h - 196, t->surface);
    ciel_canvas_frame(c, 22, 72, w - 44, h - 196, t->border);
    for (unsigned i = 0; i < CIEL_WALLPAPER_COUNT; i++) {
        ciel_radios_t row = option(w, h, (int)i);
        int y = row.box.y + row.box.height / 2;
        ciel_canvas_radios(c, row, &names[i], mode == i ? 0 : -1);
        if (i == CIEL_WALLPAPER_DEFAULT)
            ciel_canvas_icon(c, "wallpaper", w - 98, y - 12, 24);
        else if (i == CIEL_WALLPAPER_SOLID)
            ciel_canvas_fill(c, w - 122, y - 8, 76, 16, CIEL_WALLPAPER_SOLID_COLOR);
        else if (i == CIEL_WALLPAPER_GRADIENT)
            ciel_canvas_gradient(c, w - 122, y - 8, 76, 16, CIEL_WALLPAPER_GRADIENT_TOP,
                                 CIEL_WALLPAPER_GRADIENT_BOTTOM);
        else if (i == CIEL_WALLPAPER_AURORA)
            ciel_canvas_gradient(c, w - 122, y - 8, 76, 16, 0x105e62u, 0x1a1e46u);
        else if (i == CIEL_WALLPAPER_HORIZON)
            ciel_canvas_gradient(c, w - 122, y - 8, 76, 16, 0xd88864u, 0x1e1d30u);
        else {
            const char *name = pending ? pending->name : saved_name;
            ciel_canvas_text(c, 126, y - 8, w - 270, name, t->muted);
            ciel_canvas_button(c, w - 138, y - 12, 104, 24, "Browse...", false);
        }
    }
    int fit_y = h - 118;
    unsigned fit = ((unsigned)ux_flags & CIEL_UX_WP_FIT_MASK) >> CIEL_UX_WP_FIT_SHIFT;
    ciel_canvas_text(c, 22, fit_y + 5, 92, "Picture fit:", t->muted);
    for (int f = 0; f < 4; f++)
        ciel_canvas_button(c, 118 + f * 78, fit_y, 72, 24, fit_names[f], fit == (unsigned)f);
    if (error)
        ciel_canvas_text(c, 22, h - 88, w - 44, error, t->danger);
}

bool background_event(ciel_gui_event_t e, int w, int h, int *mode, int *ux_flags)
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
    bool browse = false;
    if (e.type == CIEL_GUI_MOUSE && e.code == CIEL_GUI_MOUSE_LEFT) {
        int fit_y = h - 118;
        if (e.y >= fit_y && e.y < fit_y + 24 && e.x >= 118 && e.x < 118 + 4 * 78) {
            int f = (e.x - 118) / 78;
            if ((e.x - 118) % 78 < 72 && f >= 0 && f < 4) {
                *ux_flags = (*ux_flags & ~CIEL_UX_WP_FIT_MASK) | (f << CIEL_UX_WP_FIT_SHIFT);
                return true;
            }
        }
        for (unsigned i = 0; i < CIEL_WALLPAPER_COUNT; i++)
            if (ciel_radio_at(option(w, h, (int)i), e.x, e.y) >= 0)
                item = (int)i;
        browse = item == CIEL_WALLPAPER_PICTURE && e.x >= w - 138;
    } else if (e.type == CIEL_GUI_KEY) {
        if (e.code == CIEL_KEY_RIGHT || e.code == CIEL_KEY_DOWN)
            item = (*mode + 1) % (int)CIEL_WALLPAPER_COUNT;
        if (e.code == CIEL_KEY_LEFT || e.code == CIEL_KEY_UP)
            item = (*mode + (int)CIEL_WALLPAPER_COUNT - 1) % (int)CIEL_WALLPAPER_COUNT;
        browse = (e.mods & CIEL_MOD_CTRL) && (e.ch | 32) == 'o';
    }
    if (item < 0 && !browse)
        return false;
    error = NULL;
    if (browse || (item == CIEL_WALLPAPER_PICTURE && !pending && !*saved_name)) {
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
    int r = ciel_ioctl(0, CIEL_IOCTL_WALLPAPER_IMAGE, (uintptr_t)pending);
    if (!r) {
        ciel_strlcpy(saved_name, pending->name, sizeof(saved_name));
        pending = NULL;
        ciel_resize_arena(0);
    }
    return r;
}

void background_close(void)
{
    if (picker.pid)
        ciel_portal_cancel(&picker);
}
