#include <ciel/api.h>
#include <ciel/canvas.h>
#include <ciel/string.h>
#include <stdbool.h>

/* Bounded, fixed-point outlines. Neither hint bytecode nor external
 * references are executed. Unsupported glyphs use the bitmap fallback. */
enum { POINTS = 256, GLYPH_BYTES = 2048, COMPONENTS = 12 };
typedef struct { unsigned at, bytes; } table_t;
typedef struct { int x, y; } point_t;
typedef struct {
    int winding[16][9], left, width;
    unsigned budget;
} raster_t;

static unsigned u16(const uint8_t *p) { return p[0] * 256u + p[1]; }
static int s16(const uint8_t *p) { return (int16_t)u16(p); }
static unsigned u32(const uint8_t *p) { return (u16(p) << 16) | u16(p + 2); }

static bool read_at(int fd, unsigned pos, uint8_t *p, unsigned size)
{
    if (ciel_seek(fd, pos) < 0)
        return false;
    while (size) {
        int n = ciel_read(fd, p, size);
        if (n <= 0)
            return false;
        p += n;
        size -= n;
    }
    return true;
}

static bool character_map(ciel_truetype_t *f, table_t cmap)
{
    uint8_t b[16];
    if (cmap.bytes < 4 || !read_at(f->fd, cmap.at, b, 4))
        return false;
    unsigned count = u16(b + 2);
    if (count > 64 || count > (cmap.bytes - 4) / 8)
        return false;
    for (unsigned i = 0; i < count; i++) {
        if (!read_at(f->fd, cmap.at + 4 + i * 8, b, 8))
            return false;
        unsigned platform = u16(b), encoding = u16(b + 2), at = u32(b + 4);
        if ((platform && !(platform == 3 && (encoding == 1 || encoding == 10))) ||
            at > cmap.bytes || cmap.bytes - at < 16 || !read_at(f->fd, cmap.at + at, b, 16))
            continue;
        unsigned format = u16(b);
        if (format != 4 && format != 12)
            continue;
        unsigned bytes = format == 4 ? u16(b + 2) : u32(b + 4);
        unsigned n = format == 4 ? u16(b + 6) / 2 : u32(b + 12);
        if (!n || bytes < 16 || bytes > cmap.bytes - at || n > (bytes - 16) / (format == 4 ? 8 : 12))
            continue;
        f->cmap = cmap.at + at;
        f->cmap_size = bytes;
        f->format = format;
        f->segments = n;
        if (format == 12)
            break;
    }
    return f->segments != 0;
}

static unsigned glyph_id(ciel_truetype_t *f, unsigned ch)
{
    unsigned first = 0, end = f->segments;
    uint8_t b[12];
    while (first < end) {
        unsigned mid = first + (end - first) / 2;
        if (f->format == 12) {
            if (!read_at(f->fd, f->cmap + 16 + mid * 12, b, 12))
                return 0;
            if (ch < u32(b))
                end = mid;
            else if (ch > u32(b + 4))
                first = mid + 1;
            else
                return u32(b + 8) < f->count ? u32(b + 8) + (ch - u32(b)) : 0;
            continue;
        }
        if (!read_at(f->fd, f->cmap + 14 + mid * 2, b, 2))
            return 0;
        if (ch > u16(b))
            first = mid + 1;
        else
            end = mid;
    }
    if (f->format != 4 || first == f->segments)
        return 0;
    unsigned step = 2 * f->segments, at = 16 + step + first * 2;
    for (unsigned i = 0; i < 3; i++)
        if (!read_at(f->fd, f->cmap + at + step * i, b + 2*i, 2))
            return 0;
    if (ch < u16(b))
        return 0;
    if (u16(b + 4)) {
        unsigned pos = at + 2*step + u16(b + 4) + (ch - u16(b)) * 2;
        if (pos > f->cmap_size - 2 || !read_at(f->fd, f->cmap + pos, b, 2) || !u16(b))
            return 0;
        ch = u16(b);
    }
    return (ch + u16(b + 2)) & 65535;
}

/* Record signed crossings at pixel centers in sixteenths of a pixel. */
static void edge(raster_t *r, point_t a, point_t b)
{
    int sign = 1;
    if (a.y > b.y) {
        point_t swap = a;
        a = b;
        b = swap;
        sign = -1;
    }
    for (int y = 0; y < 16; y++) {
        int scan = 16*y + 8;
        if (scan < a.y || scan >= b.y)
            continue;
        int x = a.x + (b.x - a.x) * (scan - a.y) / (b.y - a.y);
        r->winding[y][x < 0 ? 0 : x >= 128 ? 8 : (x + 7) / 16] += sign;
    }
}

static point_t midpoint(point_t a, point_t b)
{
    return (point_t){(a.x + b.x) / 2, (a.y + b.y) / 2};
}

static void contour(raster_t *r, point_t *p, uint8_t *flags, unsigned n)
{
    point_t a = flags[n-1] & 1 ? p[n-1] : flags[0] & 1 ? p[0] : midpoint(p[n-1], p[0]);
    for (unsigned i = 0; i < n; i++) {
        if (flags[i] & 1) {
            edge(r, a, p[i]);
            a = p[i];
            continue;
        }
        unsigned j = (i + 1) % n;
        point_t c = flags[j] & 1 ? p[j] : midpoint(p[i], p[j]);
        point_t previous = a;
        for (int t = 1; t <= 4; t++) {
            int u = 4 - t;
            point_t next = {(u*u*a.x + 2*u*t*p[i].x + t*t*c.x) / 16,
                            (u*u*a.y + 2*u*t*p[i].y + t*t*c.y) / 16};
            edge(r, previous, next);
            previous = next;
        }
        a = c;
    }
}

static bool simple(ciel_truetype_t *f, raster_t *r, uint8_t *b, unsigned bytes,
                   unsigned contours, int dx, int dy)
{
    point_t points[POINTS];
    uint8_t flags[POINTS];
    unsigned pos = 10 + 2 * contours;
    if (!contours || pos + 2 > bytes)
        return false;
    unsigned count = 1 + u16(b + pos - 2);
    if (count > POINTS)
        return false;
    pos += 2 + u16(b + pos);
    for (unsigned i = 0; i < count;) {
        if (pos >= bytes)
            return false;
        unsigned flag = b[pos++], repeat = 1;
        if (flag & 8) {
            if (pos >= bytes)
                return false;
            repeat += b[pos++];
        }
        if (repeat > count - i)
            return false;
        memset(flags + i, flag, repeat);
        i += repeat;
    }
    for (int axis = 0; axis < 2; axis++) {
        int value = axis ? dy : dx;
        for (unsigned i = 0; i < count; i++) {
            bool positive = flags[i] & (16 << axis);
            if (flags[i] & (2 << axis)) {
                if (pos >= bytes)
                    return false;
                value += (positive ? 1 : -1) * b[pos++];
            } else if (!positive) {
                if (pos + 2 > bytes)
                    return false;
                value += s16(b + pos);
                pos += 2;
            }
            if (value < -32768 || value > 32767)
                return false;
            int scaled = axis ? (f->ascent - value) * 256 / f->height :
                                (value - r->left) * 112 / r->width + 8;
            if (scaled < -1024 || scaled > 1024)
                return false;
            if (axis)
                points[i].y = scaled;
            else
                points[i].x = scaled;
        }
    }
    unsigned start = 0;
    for (unsigned i = 0; i < contours; i++) {
        unsigned next = 1 + u16(b + 10 + 2*i);
        if (next <= start || next > count)
            return false;
        contour(r, points + start, flags + start, next - start);
        start = next;
    }
    return true;
}

static bool outline(ciel_truetype_t *f, raster_t *r, unsigned id, int x, int y, unsigned depth)
{
    uint8_t b[GLYPH_BYTES];
    unsigned step = f->long_offsets ? 4 : 2;
    if (depth > 3 || !r->budget || id >= f->count || !read_at(f->fd, f->loca + id * step, b, 2*step))
        return false;
    r->budget--;
    unsigned start = step == 4 ? u32(b) : u16(b)*2;
    unsigned end = step == 4 ? u32(b+4) : u16(b+2)*2;
    if (end < start || end > f->size || end - start > sizeof(b))
        return false;
    if (end == start)
        return true;
    if (end - start < 10 || !read_at(f->fd, f->glyf + start, b, end - start))
        return false;
    if (!depth) {
        r->left = s16(b + 2);
        r->width = s16(b + 6) - r->left;
        if (r->width <= 0)
            return false;
        int minimum = f->height * 7 / 16;
        if (r->width < minimum) {
            r->left -= (minimum - r->width) / 2;
            r->width = minimum;
        }
    }
    if (s16(b) >= 0)
        return simple(f, r, b, end - start, u16(b), x, y);
    unsigned pos = 10, flags;
    do {
        if (pos + 6 > end - start)
            return false;
        flags = u16(b + pos);
        unsigned child = u16(b + pos + 2);
        pos += 4;
        if (!(flags & 2) || (flags & (8 | 64 | 128)) || ((flags & 1) && pos + 4 > end - start))
            return false;
        int dx = flags & 1 ? s16(b + pos) : (int8_t)b[pos];
        int dy = flags & 1 ? s16(b + pos + 2) : (int8_t)b[pos+1];
        if (!outline(f, r, child, x + dx, y + dy, depth + 1))
            return false;
        pos += flags & 1 ? 4 : 2;
    } while (flags & 32);
    return true;
}

static const uint8_t *render(void *context, uint32_t scalar)
{
    ciel_truetype_t *f = context;
    if (scalar > 0x10ffff)
        return NULL;
    ciel_glyph_cache_t *g = f->cache + scalar % f->slots;
    if (g->key == scalar + 1)
        return g->rows;
    if (g->key == (0x80000000u | scalar))
        return NULL;
    unsigned id = glyph_id(f, scalar);
    raster_t raster = {.budget = COMPONENTS};
    if (!id || !outline(f, &raster, id, 0, 0, 0)) {
        g->key = 0x80000000u | scalar;
        return NULL;
    }
    unsigned ink = 0;
    for (int y = 0; y < 16; y++) {
        int winding = 0;
        g->rows[y] = 0;
        for (int x = 0; x < 8; x++) {
            winding += raster.winding[y][x];
            if (winding)
                g->rows[y] |= 128 >> x;
        }
        ink |= g->rows[y];
    }
    /* Thin strokes can fall between scanlines in an unhinted 8x16 cell. */
    if (!ink && scalar > ' ' && scalar <= 255 && scalar != 160) {
        g->key = 0x80000000u | scalar;
        return NULL;
    }
    g->key = scalar + 1;
    return g->rows;
}

int ciel_font_truetype(ciel_font_t *font, ciel_truetype_t *face, int fd,
                       ciel_glyph_cache_t *cache, unsigned slots)
{
    enum { HEAD, HHEA, MAXP, CMAP, LOCA, GLYF, TABLES };
    static const char tags[][5] = {"head", "hhea", "maxp", "cmap", "loca", "glyf"};
    table_t tables[TABLES] = {0};
    uint8_t b[54];
    uint64_t bytes;
    if (!font || !face || !cache || !slots || slots > 65536 ||
        ciel_file_size(fd, &bytes) || bytes < 12 || bytes > INT32_MAX || !read_at(fd, 0, b, 12))
        return CIEL_ERR_INVALID;
    unsigned n = u16(b + 4);
    if (u32(b) != 65536 || n > 128)
        return CIEL_ERR_UNSUPPORTED;
    for (unsigned i = 0; i < n; i++) {
        if (!read_at(fd, 12 + 16*i, b, 16))
            return CIEL_ERR_IO;
        unsigned at = u32(b + 8), size = u32(b + 12);
        if (at > bytes || size > bytes - at)
            return CIEL_ERR_INVALID;
        for (int j = 0; j < TABLES; j++)
            if (!memcmp(tags[j], b, 4))
                tables[j] = (table_t){at, size};
    }
    if (tables[HEAD].bytes < 54 || tables[HHEA].bytes < 8 || tables[MAXP].bytes < 6 ||
        !tables[GLYF].bytes || !read_at(fd, tables[HEAD].at, b, 54) || u16(b+50) > 1)
        return CIEL_ERR_INVALID;
    ciel_truetype_t f = {.fd = fd, .long_offsets = u16(b+50), .loca = tables[LOCA].at,
                         .glyf = tables[GLYF].at, .size = tables[GLYF].bytes,
                         .cache = cache, .slots = slots};
    if (!read_at(fd, tables[MAXP].at, b, 6))
        return CIEL_ERR_IO;
    f.count = u16(b + 4);
    if (!f.count || tables[LOCA].bytes < (f.count + 1) * (f.long_offsets ? 4 : 2) ||
        !read_at(fd, tables[HHEA].at, b, 8))
        return CIEL_ERR_INVALID;
    f.ascent = s16(b + 4);
    f.height = f.ascent - s16(b + 6);
    if (f.height < 16 || !character_map(&f, tables[CMAP]))
        return CIEL_ERR_UNSUPPORTED;
    memset(cache, 0, sizeof(*cache) * slots);
    *face = f;
    *font = (ciel_font_t){.render = render, .context = face};
    return 0;
}

const ciel_font_t *ciel_font_monospace(void)
{
    static ciel_truetype_t face;
    static ciel_font_t font;
    static ciel_glyph_cache_t cache[128];
    if (font.render)
        return &font;
    char path[CIEL_PATH_MAX];
    if (ciel_path(CIEL_PATH_USER_CONFIG, "mono.ttf", path, sizeof(path)))
        return NULL;
    int fd = ciel_open(path);
    if (fd < 0)
        return NULL;
    if (ciel_font_truetype(&font, &face, fd, cache, 128)) {
        ciel_close(fd);
        return NULL;
    }
    return &font;
}
