#include "background.h"
#include <ciel/file_dialog.h>
#include <ciel/media.h>
#include <ciel/string.h>
#include <stdlib.h>

enum {
    COMBO_X = 114,
    COMBO_Y = 54,
    COMBO_H = 25,
    PANEL_X = 22,
    PANEL_Y = 90,
    GALLERY_COLS = 3,
    GALLERY_MAX = 6,
    THUMB_W = 96,
    THUMB_H = 54,
};

typedef struct {
    char name[CIEL_NAME_MAX];
    char path[CIEL_PATH_MAX];
    uint32_t *thumb;
    unsigned tw, th;
    bool is_saved;
} gallery_item_t;

typedef struct {
    const char *name;
    const char *detail;
} builtin_item_t;

static const char *const mode_names[CIEL_WALLPAPER_COUNT] = {
    "Built-in", "Solid Color", "Gradient Color", "Image"
};

/* Extensible list of built-in wallpapers. */
static const builtin_item_t builtins[] = {
    { "Default", "Theme artwork" },
};
#define BUILTIN_COUNT ((int)(sizeof(builtins) / sizeof(builtins[0])))

static ciel_file_portal_t picker;
static ciel_combo_t combo;
static ciel_wallpaper_t *pending;
static char saved_name[CIEL_NAME_MAX];
static const char *error;
static char source[CIEL_PATH_MAX];
static int builtin_selected;
static gallery_item_t gallery[GALLERY_MAX];
static int gallery_count;
static int gallery_selected = -1;
static bool gallery_scanned;

static unsigned storage(unsigned width, unsigned height)
{
    return sizeof(ciel_wallpaper_t) + width * height * sizeof(uint32_t);
}

static bool has_image_ext(const char *name)
{
    const char *dot = NULL;
    for (const char *p = name; *p; p++)
        if (*p == '.')
            dot = p + 1;
    if (!dot || !*dot)
        return false;
    char ext[8];
    unsigned n = 0;
    while (dot[n] && n + 1 < sizeof(ext)) {
        char ch = dot[n];
        if (ch >= 'A' && ch <= 'Z')
            ch = (char)(ch + ('a' - 'A'));
        ext[n++] = ch;
    }
    ext[n] = 0;
    return !strcmp(ext, "jpg") || !strcmp(ext, "jpeg") || !strcmp(ext, "png") ||
           !strcmp(ext, "bmp") || !strcmp(ext, "webp");
}

static const char *basename_of(const char *path)
{
    const char *name = path;
    for (const char *p = path; *p; p++)
        if (*p == '/')
            name = p + 1;
    return name;
}

static void gallery_free(void)
{
    for (int i = 0; i < gallery_count; i++) {
        free(gallery[i].thumb);
        gallery[i].thumb = NULL;
    }
    gallery_count = 0;
    gallery_selected = -1;
    gallery_scanned = false;
}

static uint32_t *downsample_rgba(const uint32_t *src, unsigned sw, unsigned sh,
                                 unsigned *ow, unsigned *oh)
{
    if (!sw || !sh)
        return NULL;
    unsigned dw = THUMB_W, dh = THUMB_H;
    if ((uint64_t)sw * dh > (uint64_t)sh * dw)
        dh = (unsigned)((uint64_t)sh * dw / sw);
    else
        dw = (unsigned)((uint64_t)sw * dh / sh);
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    uint32_t *out = malloc((size_t)dw * dh * sizeof(uint32_t));
    if (!out)
        return NULL;
    for (unsigned y = 0; y < dh; y++) {
        unsigned sy = (unsigned)((uint64_t)y * sh / dh);
        if (sy >= sh) sy = sh - 1;
        const uint32_t *srow = src + (size_t)sy * sw;
        uint32_t *drow = out + (size_t)y * dw;
        for (unsigned x = 0; x < dw; x++) {
            unsigned sx = (unsigned)((uint64_t)x * sw / dw);
            if (sx >= sw) sx = sw - 1;
            drow[x] = srow[sx] | 0xff000000u;
        }
    }
    *ow = dw;
    *oh = dh;
    return out;
}

static void gallery_add_file(const char *path)
{
    if (gallery_count >= GALLERY_MAX)
        return;
    for (int i = 0; i < gallery_count; i++)
        if (!gallery[i].is_saved && !strcmp(gallery[i].path, path))
            return;
    int fd = ciel_open(path);
    if (fd < 0)
        return;
    uint32_t *buf = malloc((size_t)THUMB_W * THUMB_H * sizeof(uint32_t));
    if (!buf) {
        ciel_close(fd);
        return;
    }
    unsigned tw = 0, th = 0;
    int r = ciel_image_fit(fd, buf, THUMB_W, THUMB_H, &tw, &th);
    ciel_close(fd);
    if (r || !tw || !th) {
        free(buf);
        return;
    }
    for (unsigned i = 0; i < tw * th; i++)
        buf[i] |= 0xff000000u;
    gallery_item_t *it = &gallery[gallery_count++];
    memset(it, 0, sizeof(*it));
    ciel_strlcpy(it->name, basename_of(path), sizeof(it->name));
    ciel_strlcpy(it->path, path, sizeof(it->path));
    it->thumb = buf;
    it->tw = tw;
    it->th = th;
}

static void gallery_scan_dir(const char *dir)
{
    if (!dir || !*dir || gallery_count >= GALLERY_MAX)
        return;
    int dfd = ciel_opendir(dir);
    if (dfd < 0)
        return;
    ciel_dirent_t ent;
    while (gallery_count < GALLERY_MAX && ciel_readdir(dfd, &ent) > 0) {
        if (ent.type != CIEL_DIRENT_FILE || !has_image_ext(ent.name))
            continue;
        char full[CIEL_PATH_MAX];
        size_t dl = strlen(dir);
        if (dl + 1 + strlen(ent.name) + 1 > sizeof(full))
            continue;
        ciel_strlcpy(full, dir, sizeof(full));
        if (dl && full[dl - 1] != '/')
            ciel_strlcpy(full + dl, "/", sizeof(full) - dl);
        size_t n = strlen(full);
        ciel_strlcpy(full + n, ent.name, sizeof(full) - n);
        gallery_add_file(full);
    }
    ciel_close(dfd);
}

static void gallery_add_saved(void)
{
    if (!*saved_name || gallery_count >= GALLERY_MAX)
        return;
    char path[CIEL_PATH_MAX];
    if (ciel_path(CIEL_PATH_USER_CONFIG, CIEL_WALLPAPER_FILE, path, sizeof(path)))
        return;
    int fd = ciel_open(path);
    if (fd < 0)
        return;
    ciel_wallpaper_t hdr;
    uint64_t size = 0;
    if (ciel_read(fd, &hdr, sizeof(hdr)) == sizeof(hdr) &&
        hdr.width && hdr.width <= CIEL_GUI_IMAGE_WIDTH &&
        hdr.height && hdr.height <= CIEL_GUI_IMAGE_HEIGHT &&
        !ciel_file_size(fd, &size) && size == storage(hdr.width, hdr.height)) {
        uint32_t *thumb = malloc((size_t)THUMB_W * THUMB_H * sizeof(uint32_t));
        uint32_t *rowbuf = malloc((size_t)hdr.width * sizeof(uint32_t));
        if (thumb && rowbuf) {
            unsigned dw = THUMB_W, dh = THUMB_H;
            if ((uint64_t)hdr.width * dh > (uint64_t)hdr.height * dw)
                dh = (unsigned)((uint64_t)hdr.height * dw / hdr.width);
            else
                dw = (unsigned)((uint64_t)hdr.width * dh / hdr.height);
            if (dw < 1) dw = 1;
            if (dh < 1) dh = 1;
            bool ok = true;
            for (unsigned y = 0; y < dh; y++) {
                unsigned sy = (unsigned)((uint64_t)y * hdr.height / dh);
                if (sy >= hdr.height) sy = hdr.height - 1;
                size_t off = sizeof(hdr) + (size_t)sy * hdr.width * sizeof(uint32_t);
                if (ciel_seek(fd, (uint64_t)off) < 0 ||
                    ciel_read(fd, rowbuf, hdr.width * sizeof(uint32_t)) !=
                    (int)(hdr.width * sizeof(uint32_t))) {
                    ok = false;
                    break;
                }
                uint32_t *drow = thumb + (size_t)y * dw;
                for (unsigned x = 0; x < dw; x++) {
                    unsigned sx = (unsigned)((uint64_t)x * hdr.width / dw);
                    if (sx >= hdr.width) sx = hdr.width - 1;
                    drow[x] = rowbuf[sx] | 0xff000000u;
                }
            }
            if (ok) {
                gallery_item_t *it = &gallery[gallery_count++];
                memset(it, 0, sizeof(*it));
                ciel_strlcpy(it->name, saved_name, sizeof(it->name));
                it->thumb = thumb;
                it->tw = dw;
                it->th = dh;
                it->is_saved = true;
                gallery_selected = 0;
                thumb = NULL;
            }
        }
        free(rowbuf);
        free(thumb);
    }
    ciel_close(fd);
}

static void gallery_ensure(void)
{
    if (gallery_scanned)
        return;
    gallery_scanned = true;
    gallery_add_saved();
    char dir[CIEL_PATH_MAX];
    if (!ciel_path(CIEL_PATH_PICTURES, NULL, dir, sizeof(dir)))
        gallery_scan_dir(dir);
    gallery_scan_dir("/system/wallpapers");
}

void background_load(void)
{
    gallery_free();
    combo.expanded = false;
    error = NULL;
    saved_name[0] = 0;
    builtin_selected = 0;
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

static void gallery_upsert_pending(const char *path, const ciel_wallpaper_t *wp)
{
    gallery_ensure();
    int slot = -1;
    for (int i = 0; i < gallery_count; i++) {
        if (!gallery[i].is_saved && !strcmp(gallery[i].path, path)) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        if (gallery_count < GALLERY_MAX)
            slot = gallery_count++;
        else {
            slot = GALLERY_MAX - 1;
            free(gallery[slot].thumb);
            gallery[slot].thumb = NULL;
        }
        memset(&gallery[slot], 0, sizeof(gallery[slot]));
        ciel_strlcpy(gallery[slot].name, wp->name, sizeof(gallery[slot].name));
        ciel_strlcpy(gallery[slot].path, path, sizeof(gallery[slot].path));
        gallery[slot].thumb = downsample_rgba(wp->pixels, wp->width, wp->height,
                                              &gallery[slot].tw, &gallery[slot].th);
    }
    gallery_selected = slot;
}

static bool load_picture(const char *path, int *mode)
{
    int fd = ciel_open(path);
    if (fd < 0) {
        error = ciel_strerror(fd);
        return false;
    }
    ciel_wallpaper_t *next = ciel_resize_arena(storage(CIEL_GUI_IMAGE_WIDTH, CIEL_GUI_IMAGE_HEIGHT));
    if (!next) {
        error = "Not enough memory for this picture.";
        ciel_close(fd);
        return false;
    }
    unsigned w, h;
    int r = ciel_image_fit(fd, next->pixels, CIEL_GUI_IMAGE_WIDTH, CIEL_GUI_IMAGE_HEIGHT, &w, &h);
    ciel_close(fd);
    if (r) {
        pending = NULL;
        ciel_resize_arena(0);
        error = "Unsupported image. Try JPG, PNG, BMP or WebP.";
        return false;
    }
    next->width = w;
    next->height = h;
    memset(next->name, 0, sizeof(next->name));
    ciel_strlcpy(next->name, basename_of(path), sizeof(next->name));
    ciel_strlcpy(source, path, sizeof(source));
    for (unsigned i = 0; i < w * h; i++)
        next->pixels[i] |= 0xff000000u;
    pending = next;
    *mode = CIEL_WALLPAPER_PICTURE;
    error = NULL;
    gallery_upsert_pending(path, next);
    return true;
}

static void choose(int *mode)
{
    char path[CIEL_PATH_MAX];
    if (ciel_portal_result(&picker, 0, path, sizeof(path)))
        return;
    load_picture(path, mode);
}

static ciel_combo_layout_t mode_combo_layout(int w)
{
    return (ciel_combo_layout_t){
        { COMBO_X, COMBO_Y, w - COMBO_X - 22, COMBO_H },
        (int)CIEL_WALLPAPER_COUNT, (int)CIEL_WALLPAPER_COUNT
    };
}

static void mode_choice_text(int index, char *text, size_t size, void *context)
{
    (void)context;
    if (index >= 0 && index < (int)CIEL_WALLPAPER_COUNT)
        ciel_strlcpy(text, mode_names[index], size);
}

static ciel_box_t card_box(int panel_x, int panel_y, int panel_w, int index)
{
    int pad = 12, gap = 10;
    int inner_w = panel_w - pad * 2;
    int cw = (inner_w - gap * (GALLERY_COLS - 1)) / GALLERY_COLS;
    int ch = 92;
    int col = index % GALLERY_COLS;
    int row = index / GALLERY_COLS;
    return (ciel_box_t){
        panel_x + pad + col * (cw + gap),
        panel_y + 38 + row * (ch + 10),
        cw, ch
    };
}

static void paint_mini_taskbar(ciel_canvas_t *c, int x, int y, int w, int h,
                               const ciel_gui_theme_t *t)
{
    int tb = 8;
    if (h <= tb + 4)
        return;
    ciel_canvas_fill(c, x, y + h - tb, w, tb, t->panel);
    ciel_canvas_fill(c, x, y + h - tb, w, 1, t->border);
    ciel_canvas_fill(c, x + 3, y + h - tb + 2, 14, tb - 4, t->accent);
}

static void paint_default_thumb(ciel_canvas_t *c, int x, int y, int w, int h,
                                const ciel_gui_theme_t *t)
{
    /* Miniature theme-matched Ciel default wallpaper preview with curved wave. */
    ciel_canvas_gradient(c, x, y, w, h, t->accent, t->accent_light);
    int base = y + (h * 68) / 100;
    for (int i = 0; i < w; i++) {
        int u = (i * 100) / (w > 1 ? w : 1);
        int d = u - 42;
        int dy = (d * d) / 420 - 5;
        int wy = base - dy;
        if (wy >= y + 2 && wy < y + h - 10) {
            ciel_canvas_fill(c, x + i, wy, 1, 2, 0xe8f4ff);
            ciel_canvas_fill(c, x + i, wy + 2, 1, 1, 0xa8d0f8);
        }
        int d2 = u - 74;
        int wy2 = base + 3 - (d2 * d2) / 520;
        if (wy2 >= y + 2 && wy2 < y + h - 10)
            ciel_canvas_fill(c, x + i, wy2, 1, 1, 0xd0e8ff);
    }
    paint_mini_taskbar(c, x, y, w, h, t);
}

static void paint_builtin_gallery(ciel_canvas_t *c, int w, int h)
{
    const ciel_gui_theme_t *t = c->theme;
    int px = PANEL_X, py = PANEL_Y, pw = w - 44, ph = h - 146;
    ciel_canvas_fill(c, px, py, pw, ph, t->surface);
    ciel_canvas_frame(c, px, py, pw, ph, t->border);
    ciel_canvas_text(c, px + 12, py + 11, pw - 110, "Built-in wallpapers", t->foreground);
    ciel_canvas_text(c, px + pw - 86, py + 11, 76, "1 available", t->muted);

    for (int i = 0; i < BUILTIN_COUNT; i++) {
        ciel_box_t b = card_box(px, py, pw, i);
        bool sel = (i == builtin_selected);
        ciel_canvas_fill(c, b.x, b.y, b.width, b.height, sel ? t->panel : t->background);
        ciel_canvas_frame(c, b.x, b.y, b.width, b.height, sel ? t->accent : t->border);
        if (sel)
            ciel_canvas_frame(c, b.x + 1, b.y + 1, b.width - 2, b.height - 2, t->accent);
        int tx = b.x + 6, ty = b.y + 6, tw = b.width - 12, th = 58;
        paint_default_thumb(c, tx, ty, tw, th, t);
        ciel_canvas_frame(c, tx, ty, tw, th, t->border);
        ciel_canvas_text(c, b.x + 6, b.y + 69, b.width - 12, builtins[i].name,
                         sel ? t->accent : t->foreground);
    }

    ciel_canvas_text(c, px + 12, py + ph - 24, pw - 24,
                     "Follows the active theme palette.", t->muted);
}

static void paint_solid_view(ciel_canvas_t *c, int w, int h)
{
    const ciel_gui_theme_t *t = c->theme;
    int px = PANEL_X, py = PANEL_Y, pw = w - 44, ph = h - 146;
    ciel_canvas_fill(c, px, py, pw, ph, t->surface);
    ciel_canvas_frame(c, px, py, pw, ph, t->border);
    ciel_canvas_text(c, px + 12, py + 11, pw - 24, "Solid color background", t->foreground);

    int mw = 236, mh = 132;
    if (mh > ph - 98) mh = ph - 98;
    if (mh < 64) mh = 64;
    int mx = px + (pw - mw) / 2, my = py + 38;
    ciel_canvas_fill(c, mx, my, mw, mh, CIEL_WALLPAPER_SOLID_COLOR);
    paint_mini_taskbar(c, mx, my, mw, mh, t);
    ciel_canvas_frame(c, mx, my, mw, mh, t->border);

    int sy = my + mh + 16;
    ciel_canvas_fill(c, px + 16, sy, 34, 20, CIEL_WALLPAPER_SOLID_COLOR);
    ciel_canvas_frame(c, px + 16, sy, 34, 20, t->border);
    ciel_canvas_text(c, px + 58, sy + 2, pw - 74, "Slate Blue (#243552)", t->foreground);
    ciel_canvas_text(c, px + 16, sy + 28, pw - 32,
                     "Single flat color across the desktop.", t->muted);
}

static void paint_gradient_view(ciel_canvas_t *c, int w, int h)
{
    const ciel_gui_theme_t *t = c->theme;
    int px = PANEL_X, py = PANEL_Y, pw = w - 44, ph = h - 146;
    ciel_canvas_fill(c, px, py, pw, ph, t->surface);
    ciel_canvas_frame(c, px, py, pw, ph, t->border);
    ciel_canvas_text(c, px + 12, py + 11, pw - 24, "Gradient color background", t->foreground);

    int mw = 236, mh = 132;
    if (mh > ph - 98) mh = ph - 98;
    if (mh < 64) mh = 64;
    int mx = px + (pw - mw) / 2, my = py + 38;
    ciel_canvas_gradient(c, mx, my, mw, mh, CIEL_WALLPAPER_GRADIENT_TOP,
                         CIEL_WALLPAPER_GRADIENT_BOTTOM);
    paint_mini_taskbar(c, mx, my, mw, mh, t);
    ciel_canvas_frame(c, mx, my, mw, mh, t->border);

    int sy = my + mh + 16;
    ciel_canvas_fill(c, px + 16, sy, 28, 20, CIEL_WALLPAPER_GRADIENT_TOP);
    ciel_canvas_frame(c, px + 16, sy, 28, 20, t->border);
    ciel_canvas_text(c, px + 50, sy + 2, 130, "Top #482F70", t->foreground);

    ciel_canvas_fill(c, px + 196, sy, 28, 20, CIEL_WALLPAPER_GRADIENT_BOTTOM);
    ciel_canvas_frame(c, px + 196, sy, 28, 20, t->border);
    ciel_canvas_text(c, px + 230, sy + 2, pw - 244, "Bottom #161B30", t->foreground);
    ciel_canvas_text(c, px + 16, sy + 28, pw - 32,
                     "Smooth vertical gradient across the desktop.", t->muted);
}

static void paint_image_gallery(ciel_canvas_t *c, int w, int h, int ux_flags)
{
    const ciel_gui_theme_t *t = c->theme;
    static const char *const fit_names[4] = { "Fill", "Fit", "Center", "Tile" };
    int px = PANEL_X, py = PANEL_Y, pw = w - 44, ph = h - 186;
    if (ph < 140) ph = 140;

    gallery_ensure();
    ciel_canvas_fill(c, px, py, pw, ph, t->surface);
    ciel_canvas_frame(c, px, py, pw, ph, t->border);
    ciel_canvas_text(c, px + 12, py + 11, pw - 120, "Image gallery", t->foreground);
    ciel_canvas_button(c, px + pw - 102, py + 6, 92, 24, "Browse...", false);

    if (!gallery_count) {
        int cy = py + ph / 2 - 26;
        ciel_canvas_icon(c, "wallpaper", px + pw / 2 - 16, cy, 32);
        ciel_canvas_text(c, px + 24, cy + 38, pw - 48,
                         "No images found in Pictures yet.", t->foreground);
        ciel_canvas_text(c, px + 24, cy + 56, pw - 48,
                         "Click Browse... to pick a JPG, PNG, BMP or WebP file.", t->muted);
    } else {
        for (int i = 0; i < gallery_count; i++) {
            ciel_box_t b = card_box(px, py, pw, i);
            if (b.y + b.height > py + ph - 6)
                break;
            bool sel = (i == gallery_selected);
            ciel_canvas_fill(c, b.x, b.y, b.width, b.height, sel ? t->panel : t->background);
            ciel_canvas_frame(c, b.x, b.y, b.width, b.height, sel ? t->accent : t->border);
            if (sel)
                ciel_canvas_frame(c, b.x + 1, b.y + 1, b.width - 2, b.height - 2, t->accent);
            int tx = b.x + 6, ty = b.y + 6, tw = b.width - 12, th = 58;
            ciel_canvas_fill(c, tx, ty, tw, th, 0x161a24);
            if (gallery[i].thumb &&
                c->tx < tx + tw && c->tx + c->width > tx &&
                c->ty < ty + th && c->ty + c->height > ty) {
                int dw = (int)gallery[i].tw, dh = (int)gallery[i].th;
                if (dw * th > dh * tw) {
                    dh = dh * tw / dw;
                    dw = tw;
                } else {
                    dw = dw * th / dh;
                    dh = th;
                }
                if (dw < 1) dw = 1;
                if (dh < 1) dh = 1;
                ciel_canvas_image(c, tx + (tw - dw) / 2, ty + (th - dh) / 2,
                                  dw, dh, gallery[i].thumb, gallery[i].tw, gallery[i].th);
            }
            ciel_canvas_frame(c, tx, ty, tw, th, t->border);
            ciel_canvas_text(c, b.x + 6, b.y + 69, b.width - 12, gallery[i].name,
                             sel ? t->accent : t->foreground);
        }
    }

    int fit_y = py + ph + 10;
    unsigned fit = ((unsigned)ux_flags & CIEL_UX_WP_FIT_MASK) >> CIEL_UX_WP_FIT_SHIFT;
    ciel_canvas_text(c, 22, fit_y + 5, 92, "Picture fit:", t->muted);
    for (int f = 0; f < 4; f++)
        ciel_canvas_button(c, 114 + f * 78, fit_y, 72, 24, fit_names[f], fit == (unsigned)f);
}

void background_paint(ciel_canvas_t *c, int w, int h, unsigned mode, int ux_flags)
{
    const ciel_gui_theme_t *t = c->theme;
    if (mode >= CIEL_WALLPAPER_COUNT)
        mode = CIEL_WALLPAPER_DEFAULT;

    ciel_combo_layout_t cl = mode_combo_layout(w);
    ciel_canvas_text(c, 22, COMBO_Y + 5, COMBO_X - 26, "Background:", t->foreground);
    ciel_canvas_combo(c, cl.field, mode_names[mode], true, true, combo.expanded);

    if (mode == CIEL_WALLPAPER_DEFAULT)
        paint_builtin_gallery(c, w, h);
    else if (mode == CIEL_WALLPAPER_SOLID)
        paint_solid_view(c, w, h);
    else if (mode == CIEL_WALLPAPER_GRADIENT)
        paint_gradient_view(c, w, h);
    else
        paint_image_gallery(c, w, h, ux_flags);

    if (error)
        ciel_canvas_text(c, 22, h - 54, w - 44, error, t->danger);

    if (combo.expanded)
        ciel_canvas_choices(c, cl, combo, mode_choice_text, NULL);
}

static bool point_in(ciel_box_t b, int x, int y)
{
    return x >= b.x && x < b.x + b.width && y >= b.y && y < b.y + b.height;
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
    if (e.type == CIEL_GUI_RESIZE) {
        combo.expanded = false;
        return false;
    }
    ciel_combo_layout_t cl = mode_combo_layout(w);
    if (combo.expanded) {
        if (e.type == CIEL_GUI_KEY && e.code == CIEL_KEY_TAB) {
            combo.expanded = false;
            return false;
        }
        if (ciel_combo_event(&combo, cl, &e)) {
            if (combo.highlight >= 0 && combo.highlight < (int)CIEL_WALLPAPER_COUNT) {
                *mode = combo.highlight;
                error = NULL;
                if (*mode == CIEL_WALLPAPER_PICTURE)
                    gallery_ensure();
            }
        }
        return true;
    }

    if (e.type == CIEL_GUI_MOUSE && e.code == CIEL_GUI_MOUSE_LEFT) {
        if (point_in(cl.field, e.x, e.y)) {
            int cur = (*mode >= 0 && *mode < (int)CIEL_WALLPAPER_COUNT) ? *mode : 0;
            ciel_combo_open(&combo, cl, cur);
            error = NULL;
            return true;
        }
        if (*mode == CIEL_WALLPAPER_DEFAULT) {
            int px = PANEL_X, py = PANEL_Y, pw = w - 44;
            for (int i = 0; i < BUILTIN_COUNT; i++) {
                if (point_in(card_box(px, py, pw, i), e.x, e.y)) {
                    builtin_selected = i;
                    error = NULL;
                    return true;
                }
            }
        } else if (*mode == CIEL_WALLPAPER_PICTURE) {
            int px = PANEL_X, py = PANEL_Y, pw = w - 44, ph = h - 186;
            if (ph < 140) ph = 140;
            /* Browse... button */
            if (e.x >= px + pw - 102 && e.x < px + pw - 10 &&
                e.y >= py + 6 && e.y < py + 30) {
                error = NULL;
                if (ciel_portal_beside(&picker, CIEL_FILE_OPEN, source, CIEL_PATH_PICTURES,
                                       "jpg,jpeg,bmp,png,webp"))
                    error = "Cannot open Files.";
                return true;
            }
            /* Image gallery cards */
            gallery_ensure();
            for (int i = 0; i < gallery_count; i++) {
                ciel_box_t b = card_box(px, py, pw, i);
                if (b.y + b.height > py + ph - 6)
                    break;
                if (point_in(b, e.x, e.y)) {
                    if (gallery[i].is_saved) {
                        pending = NULL;
                        ciel_resize_arena(0);
                        gallery_selected = i;
                        error = NULL;
                    } else if (load_picture(gallery[i].path, mode)) {
                        gallery_selected = i;
                    }
                    return true;
                }
            }
            /* Picture fit buttons */
            int fit_y = py + ph + 10;
            if (e.y >= fit_y && e.y < fit_y + 24 && e.x >= 114 && e.x < 114 + 4 * 78) {
                int f = (e.x - 114) / 78;
                if ((e.x - 114) % 78 < 72 && f >= 0 && f < 4) {
                    *ux_flags = (*ux_flags & ~CIEL_UX_WP_FIT_MASK) | (f << CIEL_UX_WP_FIT_SHIFT);
                    return true;
                }
            }
        }
    } else if (e.type == CIEL_GUI_KEY) {
        if ((e.mods & CIEL_MOD_CTRL) && (e.ch | 32) == 'o') {
            *mode = CIEL_WALLPAPER_PICTURE;
            error = NULL;
            if (ciel_portal_beside(&picker, CIEL_FILE_OPEN, source, CIEL_PATH_PICTURES,
                                   "jpg,jpeg,bmp,png,webp"))
                error = "Cannot open Files.";
            return true;
        }
        if (e.code == CIEL_KEY_DOWN || e.code == CIEL_KEY_UP || e.ch == ' ') {
            int cur = (*mode >= 0 && *mode < (int)CIEL_WALLPAPER_COUNT) ? *mode : 0;
            ciel_combo_open(&combo, cl, cur);
            error = NULL;
            return true;
        }
    }
    return false;
}

bool background_changed(int mode)
{
    return pending && mode == CIEL_WALLPAPER_PICTURE;
}

int background_apply(int mode)
{
    if (mode == CIEL_WALLPAPER_PICTURE && !pending && !*saved_name) {
        error = "Choose an image first.";
        return -1;
    }
    if (!background_changed(mode))
        return ciel_ioctl(0, CIEL_IOCTL_WALLPAPER, mode);
    int r = ciel_ioctl(0, CIEL_IOCTL_WALLPAPER_IMAGE, (uintptr_t)pending);
    if (!r) {
        ciel_strlcpy(saved_name, pending->name, sizeof(saved_name));
        pending = NULL;
        ciel_resize_arena(0);
        gallery_free();
    }
    return r;
}

void background_collapse(void)
{
    combo.expanded = false;
}

void background_close(void)
{
    combo.expanded = false;
    gallery_free();
    if (picker.pid)
        ciel_portal_cancel(&picker);
}
