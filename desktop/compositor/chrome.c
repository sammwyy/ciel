/* Window and shell decoration drawn directly on the framebuffer. */

#include <ciel/gfx/graphics.h>
#include <ciel/kernel.h>
#include <ciel/lib/string.h>
#include <ciel/mm/heap.h>
#include <ciel/mm/memory.h>
#include <ciel/mm/memory_policy.h>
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
    if (vs < size) {
        int gx = px * (vs - 1) * 256 / MAX(1, size - 1);
        int gy = py * (vs - 1) * 256 / MAX(1, size - 1);
        int x0 = gx >> 8, y0 = gy >> 8;
        int x1 = MIN(x0 + 1, vs - 1), y1 = MIN(y0 + 1, vs - 1);
        unsigned fx = gx & 255, fy = gy & 255;
        uint32_t c[4] = {
            icon_texel(v, x0, y0), icon_texel(v, x1, y0),
            icon_texel(v, x0, y1), icon_texel(v, x1, y1),
        };
        unsigned w[4] = {
            (256 - fx) * (256 - fy), fx * (256 - fy),
            (256 - fx) * fy,         fx * fy,
        };
        uint32_t a = 0, r = 0, g = 0, b = 0;
        for (int i = 0; i < 4; i++) {
            unsigned ta = c[i] >> 24;
            unsigned wa = (w[i] * ta + 128) >> 8;
            a += wa;
            r += ((c[i] >> 16) & 0xff) * wa;
            g += ((c[i] >> 8) & 0xff) * wa;
            b += (c[i] & 0xff) * wa;
        }
        if (!a)
            return 0;
        return (((a + 128) >> 8) << 24) | ((r / a) << 16) | ((g / a) << 8) | (b / a);
    }
    int sx0 = px * vs / size;
    int sx1 = MIN(vs, ((px + 1) * vs + size - 1) / size);
    int sy0 = py * vs / size;
    int sy1 = MIN(vs, ((py + 1) * vs + size - 1) / size);
    uint32_t a = 0, r = 0, g = 0, b = 0, wsum = 0;
    for (int y = sy0; y < sy1; y++) {
        int wy = MIN((y + 1) * size, (py + 1) * vs) - MAX(y * size, py * vs);
        if (wy <= 0)
            continue;
        for (int x = sx0; x < sx1; x++) {
            int wx = MIN((x + 1) * size, (px + 1) * vs) - MAX(x * size, px * vs);
            if (wx <= 0)
                continue;
            uint32_t w = (uint32_t)(wx * wy);
            uint32_t t = icon_texel(v, x, y);
            uint32_t ta = t >> 24;
            uint32_t wa = ta * w;
            wsum += w;
            a += wa;
            r += ((t >> 16) & 0xff) * wa;
            g += ((t >> 8) & 0xff) * wa;
            b += (t & 0xff) * wa;
        }
    }
    if (!a || !wsum)
        return 0;
    return (((a + wsum / 2) / wsum) << 24) |
           (((r + a / 2) / a) << 16) |
           (((g + a / 2) / a) << 8) |
           ((b + a / 2) / a);
}

/* Bundle icons are small square, uncompressed Windows BMPs. */
typedef struct {
    const fs_node_t *file;
    uint32_t offset;
    unsigned side, stride, bytes;
    unsigned row;
    uint8_t line[64 * 4];
    bool failed, alpha;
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
        !width || width > 64 || height != width ||
        (format != (24u << 16 | 1) && format != (32u << 16 | 1)))
        return false;
    unsigned bytes = format >> 19, stride = (width * bytes + 3) & ~3u;
    /* BI_RGB's high byte is reserved, not alpha. Only accept explicit
     * BGRA masks in a V4/V5 header so older opaque icons stay opaque. */
    if (compression) {
        const uint32_t bgra[] = {0xff0000, 0xff00, 0xff, 0xff000000};
        uint32_t masks[4];
        if (compression != 3 || bytes != 4 || (header != 108 && header != 124) ||
            offset < 14+header || !fs_read_at(file, 54, masks, sizeof(masks)) ||
            memcmp(masks, bgra, sizeof(masks)))
            return false;
    }
    if (stride * height > file->size - offset)
        return false;
    *icon = (bundle_icon_t){ .file = file, .offset = offset, .side = width,
                             .stride = stride, .bytes = bytes, .row = height,
                             .alpha = compression != 0 };
    return true;
}

static uint32_t sample_bundle(bundle_icon_t *icon, int size, int x, int y)
{
    unsigned row = icon->side - 1 - y * icon->side / size;
    if (icon->failed)
        return 0;
    if (row != icon->row) {
        uint64_t pos = icon->offset + (uint64_t)row * icon->stride;
        if (!fs_read_at(icon->file, pos, icon->line, icon->stride)) {
            icon->failed = true;
            return 0;
        }
        icon->row = row;
    }
    const uint8_t *p = icon->line + x * icon->side / size * icon->bytes;
    uint32_t alpha = icon->alpha ? p[3] : 255;
    return (alpha << 24) | (p[2] << 16) | (p[1] << 8) | p[0];
}

/* Box-filter a row at a time. Read each source scanline once, without
 * allocating a second icon or averaging transparent RGB into the edges. */
static void reduce_bundle(bundle_icon_t *bmp, unsigned size, uint32_t *out)
{
    unsigned side = bmp->side;
    for (unsigned y = 0; y < size; y++) {
        struct { unsigned a, r, g, b; } sum[64] = {0};
        unsigned start = y*side/size, end = (y+1)*side/size;
        for (unsigned sy = start; sy < end; sy++)
            for (unsigned x = 0; x < size; x++)
                for (unsigned sx = x*side/size; sx < (x+1)*side/size; sx++) {
                    uint32_t t = sample_bundle(bmp, side, sx, sy), a = t >> 24;
                    sum[x].a += a;
                    sum[x].r += a*((t >> 16)&255);
                    sum[x].g += a*((t >> 8)&255);
                    sum[x].b += a*(t&255);
                }
        for (unsigned x = 0; x < size; x++) {
            unsigned n = (end-start)*((x+1)*side/size-x*side/size);
            unsigned a = sum[x].a;
            *out++ = a ? (a/n << 24) | (sum[x].r/a << 16) |
                         (sum[x].g/a << 8) | sum[x].b/a : 0;
        }
    }
}

/* BSP-only MRU list. Revalidate bundle membership before a lookup; never
 * retain a borrowed vnode, a catalog string or the caller's output buffer. */
typedef struct {
    char name[CIEL_ICON_KEY_MAX];
    uint32_t revision;
    uint64_t id;
    int size;
    uint32_t pixels[];
} icon_image_t;

static icon_image_t *images[16];
static unsigned image_count, image_bytes, image_generation;

static void evict_icon(void)
{
    icon_image_t *img = images[--image_count];
    image_bytes -= img->size * img->size * sizeof(uint32_t);
    kfree(img);
}

void icon_cache_clear(void)
{
    while (image_count)
        evict_icon();
}

static const uint32_t *shared_icon(const char *name, int size, const custom_icon_t *v,
                                   bundle_icon_t *bmp)
{
    if (image_generation != catalog_generation()) {
        icon_cache_clear();
        image_generation = catalog_generation();
    }
    if (size < 8 || size > 64 || strlen(name) >= CIEL_ICON_KEY_MAX)
        return NULL;
    uint32_t revision = v ? 0 : bmp->file->revision;
    uint64_t id = v ? 0 : bmp->file->vnode.id;
    icon_image_t *img = NULL;
    unsigned i;
    for (i = 0; i < image_count; i++) {
        img = images[i];
        if (img->size == size && img->revision == revision && img->id == id &&
            !strcmp(img->name, name))
            break;
    }
    if (i == image_count) {
        if (pmm_free_bytes() < 1024 * 1024)
            return NULL;
        unsigned limit = memory_policy()->cache_windows ? 48 * 1024 : 16 * 1024;
        unsigned bytes = size * size * sizeof(uint32_t);
        while (image_count == ARRAY_SIZE(images) || image_bytes + bytes > limit)
            evict_icon();
        img = kmalloc(sizeof(*img) + bytes);
        if (!img)
            return NULL;
        strlcpy(img->name, name, sizeof(img->name));
        img->revision = revision;
        img->id = id;
        img->size = size;
        if (!v && bmp->alpha && bmp->side > (unsigned)size)
            reduce_bundle(bmp, size, img->pixels);
        else
            for (int y = 0; y < size; y++)
                for (int x = 0; x < size; x++)
                    img->pixels[y * size + x] = v ? icon_sample(v, size, x, y) :
                                                    sample_bundle(bmp, size, x, y);
        if (!v && bmp->failed) {
            kfree(img);
            return NULL;
        }
        image_bytes += bytes;
        i = image_count++;
    }
    memmove(images + 1, images, i * sizeof(*images));
    images[0] = img;
    return img->pixels;
}

bool icon_render(const char *name, int size, uint32_t *out)
{
    if (!name || size <= 0 || !out)
        return false;
    int drawn = size;
    bundle_icon_t icon;
    const custom_icon_t *v = icon_pick(name, size, &drawn);
    if (!v && !bundle_icon(name, &icon))
        return false;
    const uint32_t *pixels = shared_icon(name, drawn, v, &icon);
    int offset = (size - drawn) / 2;
    if (size != drawn)
        memset(out, 0, (size_t)size * size * sizeof(uint32_t));
    for (int y = 0; y < drawn; y++) {
        uint32_t *row = out + (y + offset) * size + offset;
        if (pixels)
            memcpy(row, pixels + y * drawn, drawn * sizeof(*row));
        else
            for (int x = 0; x < drawn; x++)
                row[x] = v ? icon_sample(v, drawn, x, y) : sample_bundle(&icon, drawn, x, y);
    }
    return v || !icon.failed;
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
    /* Exact-size atlas texels are already cheap to draw directly. */
    const uint32_t *pixels = v && drawn == v->size ? NULL : shared_icon(name, drawn, v, &icon);
    for (int py = area.y; py < area.y + area.h; py++) {
        size_t roff = fb_row_index(fb, py) * fb->width;
        if (fb->buf_bpp == 16) {
            uint16_t *row16 = (uint16_t *)fb->back + roff;
            for (int px = area.x; px < area.x + area.w; px++) {
                uint32_t s = pixels ? pixels[(py - y) * drawn + px - x] :
                             v ? icon_sample(v, drawn, px - x, py - y) :
                                 sample_bundle(&icon, drawn, px - x, py - y);
                uint32_t alpha = s >> 24;
                if (alpha == 255) {
                    row16[px] = rgb565(s & 0x00ffffffu);
                } else if (alpha) {
                    uint32_t d = rgb565_to_888(row16[px]);
                    unsigned t = alpha + (alpha >> 7);
                    unsigned rb = ((d & 0xff00ffu) * (256u - t) + (s & 0xff00ffu) * t + 0x800080u) >> 8;
                    unsigned g = ((d & 0x00ff00u) * (256u - t) + (s & 0x00ff00u) * t + 0x008000u) >> 8;
                    row16[px] = rgb565((rb & 0xff00ffu) | (g & 0x00ff00u));
                }
            }
        } else {
            uint32_t *row = fb->back + roff;
            for (int px = area.x; px < area.x + area.w; px++) {
                uint32_t s = pixels ? pixels[(py - y) * drawn + px - x] :
                             v ? icon_sample(v, drawn, px - x, py - y) :
                                 sample_bundle(&icon, drawn, px - x, py - y);
                uint32_t alpha = s >> 24;
                if (alpha == 255) {
                    row[px] = s & 0x00ffffffu;
                } else if (alpha) {
                    uint32_t d = row[px];
                    unsigned t = alpha + (alpha >> 7);
                    unsigned rb = ((d & 0xff00ffu) * (256u - t) + (s & 0xff00ffu) * t + 0x800080u) >> 8;
                    unsigned g = ((d & 0x00ff00u) * (256u - t) + (s & 0x00ff00u) * t + 0x008000u) >> 8;
                    row[px] = (rb & 0xff00ffu) | (g & 0x00ff00u);
                }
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
    gfx_bevel(r.x + 1, r.y + 1, r.w - 2, r.h - 2, COLOR_PANEL_LIGHT,
              desktop_colors->inactive);
    gfx_rect(r.x, r.y, r.w, r.h, border);
}

void widget_text_centered(rect_t r, const char *text, color_t color)
{
    int tw = gfx_text_width(text);
    gfx_clip_push(r);
    gfx_text(r.x + (r.w - tw) / 2, r.y + (r.h - FONT_H) / 2, text, color);
    gfx_clip_pop();
}
