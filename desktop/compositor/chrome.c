/* Window and shell decoration drawn directly on the framebuffer. */

#include <ciel/gfx/graphics.h>
#include <ciel/kernel.h>
#include <ciel/lib/string.h>
#include <ciel/window_manager.h>
#include "../icons.h"

/* Icons */

/* The atlas stores each icon at a few hand-tuned sizes. Pick the variant
 * that looks best at `size`: an exact match, a slightly smaller one drawn
 * centred (crisper than resampling), a larger one box-filtered down, or as
 * a last resort the largest one scaled up. *drawn is the edge length that
 * ends up on screen. */
static const custom_icon_t *icon_pick(const char *name, int size, int *drawn)
{
    size_t first = ARRAY_SIZE(custom_icons);
    for (size_t i = 0; i < ARRAY_SIZE(custom_icons); i++)
        if (strcmp(custom_icons[i].name, name) == 0) {
            first = i;
            break;
        }
    if (first == ARRAY_SIZE(custom_icons))
        return NULL;
    size_t last = first;
    while (last + 1 < ARRAY_SIZE(custom_icons) &&
           strcmp(custom_icons[last + 1].name, name) == 0)
        last++;

    const custom_icon_t *below = NULL, *above = NULL;
    for (size_t i = first; i <= last; i++) {
        const custom_icon_t *v = &custom_icons[i];
        if (v->size == size) {
            *drawn = size;
            return v;
        }
        if (v->size < size)
            below = v;
        else if (!above)
            above = v;
    }
    if (below && size - below->size <= MAX(2, size / 8)) {
        *drawn = below->size;
        return below;
    }
    *drawn = size;
    return above ? above : &custom_icons[last];
}

static uint32_t icon_texel(const custom_icon_t *v, int x, int y)
{
    return icon_atlas.palette[icon_atlas.pixels[v->y + y][v->x + x]];
}

/* Non-premultiplied ARGB of output pixel (px, py) of `v` drawn at `size`. */
static uint32_t icon_sample(const custom_icon_t *v, int size, int px, int py)
{
    int vs = v->size;
    if (vs == size)
        return icon_texel(v, px, py);
    if (vs < size)
        return icon_texel(v, px * vs / size, py * vs / size);
    int x0 = px * vs / size, x1 = MAX(x0 + 1, (px + 1) * vs / size);
    int y0 = py * vs / size, y1 = MAX(y0 + 1, (py + 1) * vs / size);
    uint32_t a = 0, r = 0, g = 0, b = 0, n = 0;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++, n++) {
            uint32_t t = icon_texel(v, x, y);
            uint32_t ta = t >> 24;
            a += ta;
            r += ((t >> 16) & 0xff) * ta;
            g += ((t >> 8) & 0xff) * ta;
            b += (t & 0xff) * ta;
        }
    if (!a)
        return 0;
    return ((a / n) << 24) | ((r / a) << 16) | ((g / a) << 8) | (b / a);
}

/* Bundle icons are small square, uncompressed Windows BMPs. Sample
 * directly from the validated file; no decoded image or user pointer lives
 * across a catalog refresh. */
typedef struct {
    const fs_node_t *file;
    uint32_t offset;
    unsigned side, stride, bytes;
} bundle_icon_t;

static bool bundle_icon(const char *key, bundle_icon_t *icon)
{
    if (*key != '@')
        return false;
    const fs_node_t *file = catalog_icon(key + 1);
    uint8_t data[54];
    if (!fs_read_at(file, 0, data, sizeof(data)))
        return false;
    uint32_t offset, width, height, format, compression, header;
    memcpy(&offset, data + 10, 4);
    memcpy(&header, data + 14, 4);
    memcpy(&width, data + 18, 4);
    memcpy(&height, data + 22, 4);
    memcpy(&format, data + 26, 4);
    memcpy(&compression, data + 30, 4);
    if (memcmp(data, "BM", 2) || header < 40 || offset < 54 || offset > file->size ||
        !width || width > 64 || height != width || compression ||
        (format != (24u << 16 | 1) && format != (32u << 16 | 1)))
        return false;
    unsigned bytes = format >> 19, stride = (width * bytes + 3) & ~3u;
    if (stride * height > file->size - offset)
        return false;
    *icon = (bundle_icon_t){ file, offset, width, stride, bytes };
    return true;
}

static uint32_t sample_bundle(const bundle_icon_t *icon, int size, int x, int y)
{
    uint8_t p[4];
    uint32_t pos = icon->offset +
        (icon->side - 1 - y * icon->side / size) * icon->stride +
        x * icon->side / size * icon->bytes;
    if (!fs_read_at(icon->file, pos, p, icon->bytes))
        return 0;
    return 0xff000000u | (p[2] << 16) | (p[1] << 8) | p[0];
}

bool icon_render(const char *name, int size, uint32_t *out)
{
    bundle_icon_t icon;
    if (name && size > 0 && bundle_icon(name, &icon)) {
        for (int y = 0; y < size; y++)
            for (int x = 0; x < size; x++)
                out[y * size + x] = sample_bundle(&icon, size, x, y);
        return true;
    }
    int drawn;
    const custom_icon_t *v;
    if (!name || size <= 0 || !(v = icon_pick(name, size, &drawn)))
        return false;
    int offset = (size - drawn) / 2;
    memset(out, 0, (size_t)size * size * sizeof(uint32_t));
    for (int y = 0; y < drawn; y++)
        for (int x = 0; x < drawn; x++)
            out[(size_t)(y + offset) * size + x + offset] =
                icon_sample(v, drawn, x, y);
    return true;
}

bool widget_icon_name(int x, int y, int size, const char *name)
{
    if (!name || size <= 0 || !gfx_active())
        return false;
    int drawn = size;
    bundle_icon_t icon;
    const custom_icon_t *v = icon_pick(name, size, &drawn);
    if (!v && !bundle_icon(name, &icon))
        return false;
    x += (size - drawn) / 2;
    y += (size - drawn) / 2;
    const fb_info_t *fb = gfx_info();
    rect_t area = rect_intersect(rect_make(x, y, drawn, drawn),
                                 gfx_clip_current());
    if (rect_empty(area))
        return true;
    for (int py = area.y; py < area.y + area.h; py++) {
        uint32_t *row = fb->back + (size_t)py * fb->width;
        for (int px = area.x; px < area.x + area.w; px++) {
            uint32_t s = v ? icon_sample(v, drawn, px - x, py - y) :
                             sample_bundle(&icon, drawn, px - x, py - y);
            uint32_t alpha = s >> 24;
            if (alpha == 255) {
                row[px] = s & 0x00ffffffu;
            } else if (alpha) {
                uint32_t d = row[px];
                row[px] = RGB((RGB_R(s) * alpha + RGB_R(d) * (255 - alpha)) / 255,
                              (RGB_G(s) * alpha + RGB_G(d) * (255 - alpha)) / 255,
                              (RGB_B(s) * alpha + RGB_B(d) * (255 - alpha)) / 255);
            }
        }
    }
    gfx_mark_dirty(area.x, area.y, area.w, area.h);
    return true;
}

static const char *widget_icon_resource(icon_t icon)
{
    static const char *const names[ICON_COUNT] = {
        [ICON_TERMINAL] = "terminal",
        [ICON_FOLDER] = "folder",
        [ICON_FILE] = "file",
        [ICON_INFO] = "info",
        [ICON_CHIP] = "chip",
        [ICON_POWER] = "power",
        [ICON_RESTART] = "restart",
        [ICON_EDITOR] = "editor",
        [ICON_CIEL] = "ciel",
        [ICON_BACK] = "back",
        [ICON_FORWARD] = "forward",
        [ICON_UP] = "up",
        [ICON_HOME] = "home",
        [ICON_DRIVE] = "drive",
        [ICON_REFRESH] = "refresh",
        [ICON_SAVE] = "save",
        [ICON_NEW] = "new",
        [ICON_UNDO] = "undo",
        [ICON_REDO] = "redo",
        [ICON_PLAY] = "play",
        [ICON_PAUSE] = "pause",
        [ICON_VOLUME] = "volume",
        [ICON_VOLUME_MUTE] = "volume_mute",
        [ICON_NETWORK] = "network",
        [ICON_NETWORK_OFF] = "network_off",
        [ICON_MEMORY] = "memory",
        [ICON_SETTINGS] = "settings",
        [ICON_TASKMGR] = "taskmgr",
        [ICON_COMPUTER] = "computer",
        [ICON_APP] = "app",
        [ICON_MENU_FOLDER] = "menu_folder",
        [ICON_MUSIC] = "music",
        [ICON_IMAGE] = "image",
        [ICON_CALCULATOR] = "calculator",
        [ICON_CALENDAR] = "calendar",
        [ICON_CLOCK] = "clock",
        [ICON_DESKTOP] = "desktop",
        [ICON_LOGOUT] = "logout",
        [ICON_USER] = "user",
        [ICON_WARNING] = "warning",
        [ICON_ERROR] = "error",
    };
    return icon >= 0 && icon < ICON_COUNT ? names[icon] : NULL;
}

void widget_icon(int x, int y, int size, icon_t icon)
{
    const char *name = widget_icon_resource(icon);
    if (name)
        (void)widget_icon_name(x, y, size, name);
}

/* Shell decorations */

void widget_panel(rect_t r, color_t fill, color_t border)
{
    gfx_fill_rect(r.x, r.y, r.w, r.h, fill);
    gfx_bevel(r.x + 1, r.y + 1, r.w - 2, r.h - 2, RGB(0xf8, 0xfa, 0xfe),
              RGB(0xb4, 0xc4, 0xd9));
    gfx_rect(r.x, r.y, r.w, r.h, border);
}

void widget_text_centered(rect_t r, const char *text, color_t color)
{
    int tw = gfx_text_width(text);
    gfx_clip_push(r);
    gfx_text(r.x + (r.w - tw) / 2, r.y + (r.h - FONT_H) / 2, text, color);
    gfx_clip_pop();
}
