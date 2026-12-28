#include <css.h>
#include <string.h>

static bool space(char c)
{
    return c == ' ' || (c >= '\t' && c <= '\r');
}

static char *trim(char *s)
{
    while (space(*s))
        s++;
    size_t n = strlen(s);
    while (n && space(s[n - 1]))
        s[--n] = 0;
    return s;
}

static char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? c + 32 : c;
}

static bool color(const char *s, uint32_t *out)
{
    static const struct { const char *name; uint32_t rgb; } names[] = {
        {"black", 0}, {"white", 0xffffff}, {"red", 0xff0000}, {"blue", 0xff},
        {"green", 0x008000}, {"gray", 0x808080}, {"grey", 0x808080}, {"silver", 0xc0c0c0},
        {"teal", 0x008080}, {"navy", 0x000080}, {"maroon", 0x800000}, {"purple", 0x800080},
        {"orange", 0xffa500}, {"yellow", 0xffff00}, {"olive", 0x808000}, {"lime", 0x00ff00},
        {"aqua", 0x00ffff}, {"fuchsia", 0xff00ff}, {"transparent", CSS_TRANSPARENT}
    };
    uint32_t value = 0;
    if (!strncmp(s, "light-dark(", 11)) {
        const char *end = strchr(s + 11, ',');
        char first[24];
        if (!end || end - (s + 11) >= (int)sizeof(first))
            return false;
        memcpy(first, s + 11, end - (s + 11));
        first[end - (s + 11)] = 0;
        return color(trim(first), out);
    } else if (*s == '#') {
        size_t n = strlen(++s);
        if (n != 3 && n != 4 && n != 6 && n != 8)
            return false;
        while (*s) {
            int d = *s >= '0' && *s <= '9' ? *s - '0' :
                    *s >= 'a' && *s <= 'f' ? *s - 'a' + 10 : -1;
            if (d < 0)
                return false;
            value = n <= 4 ? value * 256 + d * 17 : value * 16 + d;
            s++;
        }
        if (n == 4 || n == 8)
            value = (value & 255) ? (value >> 8) | ((255u - (value & 255)) << 24) : CSS_TRANSPARENT;
    } else if (!strncmp(s, "rgb(", 4)) {
        s += 4;
        for (int k = 0; k < 3; k++) {
            while (space(*s))
                s++;
            if (*s < '0' || *s > '9')
                return false;
            unsigned v = 0;
            while (*s >= '0' && *s <= '9') {
                v = v * 10 + *s++ - '0';
                if (v > 255)
                    return false;
            }
            while (space(*s))
                s++;
            if (*s++ != (k == 2 ? ')' : ','))
                return false;
            value = value * 256 + v;
        }
        if (*s)
            return false;
    } else {
        for (unsigned i = 0; i < sizeof(names) / sizeof(*names); i++)
            if (!strcmp(s, names[i].name)) {
                *out = names[i].rgb;
                return true;
            }
        return false;
    }
    *out = value;
    return true;
}

enum { COLOR = 1, BACKGROUND = 2, DISPLAY = 4, ALIGN = 8, SIZE = 16,
       MARGIN = 32, PADDING = 64, BOLD = 128, ITALIC = 256, UNDERLINE = 512, PRE = 1024,
       WIDTH = 2048, MAX_WIDTH = 4096, HEIGHT = 8192, MIN_HEIGHT = 16384, GAP = 32768,
       GRID = 1 << 16, JUSTIFY = 1 << 17, ITEMS = 1 << 18, COLUMN = 1 << 19,
       WRAP = 1 << 20, GROW = 1 << 21, LINE = 1 << 22, MARKER = 1 << 23,
       IMAGE = 1 << 24, BORDER = 1 << 25, FLOAT = 1 << 26, VERTICAL = 1 << 27,
       INDENT = 1 << 28, MONO = 1 << 29, COLLAPSE = 1 << 30 };
#define POSITION (UINT64_C(1) << 31)
#define POINTER (UINT64_C(1) << 32)
#define ORDER (UINT64_C(1) << 33)
#define SPAN (UINT64_C(1) << 34)
#define CLIP (UINT64_C(1) << 35)
#define PAINT (UINT64_C(1) << 36)

/* Store tenths so fractional rem/em lengths don't require floating point. */
static bool measure(const char **text, css_length_t *out, bool multiplier)
{
    const char *s = *text;
    unsigned n = 0;
    while (*s >= '0' && *s <= '9') {
        n = n * 10 + *s++ - '0';
        if (n > 6000)
            return false;
    }
    n *= 10;
    if (*s == '.' && s[1] >= '0' && s[1] <= '9') {
        n += s[1] - '0';
        s += 2;
        while (*s >= '0' && *s <= '9')
            s++;
    }
    if (s == *text)
        return false;
    unsigned unit = CSS_PX;
    if (!strncmp(s, "px", 2)) s += 2;
    else if (*s == '%') unit = CSS_PERCENT, s++;
    else if (!strncmp(s, "em", 2)) unit = CSS_EM, s += 2;
    else if (!strncmp(s, "rem", 3)) n = n > 4000 ? 64000 : n * 16, s += 3;
    else if (!strncmp(s, "vh", 2)) unit = CSS_VH, s += 2;
    else if (!strncmp(s, "vw", 2)) unit = CSS_VW, s += 2;
    else if (multiplier) unit = CSS_EM;
    else if (n) return false;
    *out = (css_length_t){n, unit};
    *text = s;
    return true;
}

static bool length(const char **text, css_length_t *out)
{
    return measure(text, out, false);
}

int css_pixels(css_length_t len, int parent, int font, int width, int height)
{
    int base = len.unit == CSS_VW ? width : len.unit == CSS_VH ? height :
               len.unit == CSS_EM ? font : parent;
    if (len.unit == CSS_PX)
        return len.value / 10;
    if (base < 0 || base > 32767)
        return 0;
    return len.value * base / (len.unit == CSS_EM ? 10 : 1000);
}

static void edges(css_rule_t *r, const char *v, bool margin)
{
    css_length_t a[4] = {0};
    unsigned n = 0;
    bool center = false;
    while (*v && n < 4) {
        if (margin && !strncmp(v, "auto", 4)) {
            center = true;
            v += 4;
        } else if (!length(&v, &a[n]))
            return;
        n++;
        while (space(*v)) v++;
    }
    if (!n || *v)
        return;
    if (n == 1) a[1] = a[0];
    if (n <= 2) a[2] = a[0];
    if (n <= 3) a[3] = a[1];
    css_style_t *s = &r->values;
    memcpy(margin ? s->outer : s->inset, a, sizeof(a));
    r->sides |= margin ? 0xf0 : 0x0f;
    int px = css_pixels(a[0], 0, 16, 0, 0);
    if (margin) {
        s->margin = px > 255 ? 255 : px;
        s->auto_margin = center;
    } else
        s->padding = px > 255 ? 255 : px;
    r->mask |= margin ? MARGIN : PADDING;
}

static void columns(css_rule_t *r, const char *v)
{
    css_style_t *s = &r->values;
    unsigned count = 0;
    if (!strncmp(v, "repeat(", 7)) {
        v += 7;
        while (space(*v)) v++;
        if (!strncmp(v, "auto-fit", 8) || !strncmp(v, "auto-fill", 9)) {
            const char *min = strstr(v, "minmax(");
            if (!min) return;
            min += 7;
            while (space(*min)) min++;
            if (!length(&min, &s->min_track)) return;
        } else {
            while (*v >= '0' && *v <= '9') {
                count = count * 10 + *v++ - '0';
                if (count > 12) return;
            }
            if (!count || !strchr(v, ',') || !strchr(v, ')')) return;
        }
        memset(s->tracks, 1, sizeof(s->tracks));
        memset(s->fixed, 0, sizeof(s->fixed));
    } else {
        bool fractional = false;
        while (*v && count < 12) {
            unsigned weight = 0;
            while (*v >= '0' && *v <= '9') {
                weight = weight * 10 + *v++ - '0';
                if (weight > 6000) return;
            }
            s->fixed[count] = 0;
            if (*v == '.' && v[1] >= '0' && v[1] <= '9') {
                if (!fractional)
                    for (unsigned i = 0; i < count; i++) {
                        if (s->tracks[i] > 25) return;
                        s->tracks[i] *= 10;
                    }
                fractional = true;
                weight = weight * 10 + v[1] - '0';
                v += 2;
                if (strncmp(v, "fr", 2)) return;
            } else if (fractional && !strncmp(v, "fr", 2))
                weight *= 10;
            if (!strncmp(v, "fr", 2) && weight && weight <= 255) v += 2;
            else if (!strncmp(v, "px", 2) && weight) {
                s->fixed[count] = weight;
                weight = 0;
                v += 2;
            }
            else if (!strncmp(v, "auto", 4)) weight = 0, v += 4;
            else return;
            s->tracks[count++] = weight;
            while (space(*v)) v++;
        }
        if (*v || !count) return;
    }
    s->columns = count;
    r->mask |= GRID;
}

static void border(css_rule_t *r, const char *key, const char *v)
{
    unsigned mask = !strcmp(key, "border") ? 15 : !strcmp(key, "border-top") ? 1 :
        !strcmp(key, "border-right") ? 2 : !strcmp(key, "border-bottom") ? 4 :
        !strcmp(key, "border-left") ? 8 : 0;
    css_length_t len = {0};
    bool dotted = false;
    uint32_t rgb = 0;
    if (!mask)
        return;
    if (strcmp(v, "none") && strcmp(v, "0")) {
        if (!length(&v, &len) || len.unit != CSS_PX || len.value > 160)
            return;
        while (space(*v)) v++;
        dotted = !strncmp(v, "dotted", 6);
        if (!dotted && strncmp(v, "solid", 5))
            return;
        v += dotted ? 6 : 5;
        while (space(*v)) v++;
        if (*v && !color(v, &rgb))
            return;
    }
    for (int i = 0; i < 4; i++)
        if (mask & (1 << i)) {
            r->values.border[i] = len.value / 10;
            r->values.border_color[i] = rgb;
        }
    r->values.dotted = (r->values.dotted & ~mask) | (dotted ? mask : 0);
    r->borders |= mask;
    r->mask |= BORDER;
}

static void font(css_rule_t *r, const char *v)
{
    bool bold = false, italic = false;
    if (*v >= '1' && *v <= '9' && v[1] == '0' && v[2] == '0' && space(v[3])) {
        bold = *v >= '6';
        v += 3;
        while (space(*v)) v++;
    }
    while (*v && (*v < '0' || *v > '9')) {
        if (!strncmp(v, "bold ", 5)) bold = true, v += 5;
        else if (!strncmp(v, "italic ", 7)) italic = true, v += 7;
        else if (!strncmp(v, "normal ", 7)) v += 7;
        else return;
        while (space(*v)) v++;
    }
    css_length_t size, line = {0};
    if (!length(&v, &size))
        return;
    int px = css_pixels(size, 16, 16, 0, 0);
    if (px < 1 || px > 255)
        return;
    while (space(*v)) v++;
    if (*v == '/') {
        v++;
        while (space(*v)) v++;
        if (!measure(&v, &line, true))
            return;
    }
    int height = css_pixels(line, px, px, 0, 0);
    r->values.size = px;
    r->values.line = height > 255 ? 255 : height;
    r->values.bold = bold;
    r->values.italic = italic;
    r->values.mono = strstr(v, "monospace") != NULL;
    r->mask |= SIZE | LINE | BOLD | ITALIC | MONO;
}

static char *delimiter(char *s, char want);

/* Use the base layer of a stack; approximate gradients by their end stops. */
static bool gradient(css_style_t *style, char *v)
{
    char *start = strstr(v, "gradient(");
    if (!start)
        return false;
    char *end = delimiter(start + 9, ')');
    if (!*end)
        return false;
    *end = 0;
    uint32_t first = CSS_TRANSPARENT, last = CSS_TRANSPARENT;
    for (char *p = start + 9; *p;) {
        char *next = delimiter(p, ',');
        if (*next) *next++ = 0;
        p = trim(p);
        char *stop = p;
        while (*stop && !space(*stop)) stop++;
        *stop = 0;
        uint32_t rgb;
        if (color(p, &rgb) && rgb != CSS_TRANSPARENT) {
            if (first == CSS_TRANSPARENT) first = rgb;
            last = rgb;
        }
        p = next;
    }
    if (first == CSS_TRANSPARENT)
        return false;
    style->background = first;
    style->gradient_end = last;
    style->gradient = first != last;
    return true;
}

static void background(css_rule_t *r, char *v, css_image_fn image, void *ctx)
{
    char *comma;
    while (*(comma = delimiter(v, ',')))
        v = trim(comma + 1);
    char *url = strstr(v, "url(");
    if (!url) {
        if (color(v, &r->values.background) || gradient(&r->values, v)) {
            r->values.image = 0;
            r->mask |= IMAGE | BACKGROUND;
        }
        return;
    }
    *url = 0;
    url += 4;
    char *end = strchr(url, ')');
    if (!end)
        return;
    *end++ = 0;
    url = trim(url);
    size_t n = strlen(url);
    if (n >= 2 && (*url == '\'' || *url == '"') && url[n - 1] == *url) {
        url[n - 1] = 0;
        url++;
    }
    r->values.background = CSS_TRANSPARENT;
    color(trim(v), &r->values.background);
    r->values.image = *url && image ? image(ctx, url) : 0;
    unsigned flags = strstr(end, "no-repeat") ? 0 : strstr(end, "repeat-x") ? CSS_REPEAT_X :
        strstr(end, "repeat-y") ? CSS_REPEAT_Y : CSS_REPEAT_X | CSS_REPEAT_Y;
    if (strstr(end, "center")) {
        if (!strstr(end, "left") && !strstr(end, "right")) flags |= CSS_CENTER_X;
        if (!strstr(end, "top") && !strstr(end, "bottom")) flags |= CSS_CENTER_Y;
    }
    r->values.pattern = flags;
    r->mask |= IMAGE | BACKGROUND;
}

static void property(css_rule_t *r, const char *key, const char *v)
{
    css_style_t *s = &r->values;
    if (!strcmp(key, "color")) {
        if (color(v, &s->color))
            r->mask |= COLOR;
    } else if (!strcmp(key, "background-color")) {
        if (color(v, &s->background))
            r->mask |= BACKGROUND;
    } else if (!strcmp(key, "background-clip")) {
        s->clip_text = !strcmp(v, "text");
        r->mask |= CLIP;
    } else if (!strcmp(key, "position")) {
        s->fixed_position = !strcmp(v, "fixed");
        s->absolute = !strcmp(v, "absolute");
        r->mask |= POSITION;
    } else if (!strcmp(key, "pointer-events")) {
        s->inert = !strcmp(v, "none");
        r->mask |= POINTER;
    } else if (!strcmp(key, "order")) {
        bool negative = *v == '-';
        if (negative) v++;
        if (*v < '0' || *v > '9') return;
        int order = 0;
        while (*v >= '0' && *v <= '9') {
            order = order * 10 + *v++ - '0';
            if (order > 127) return;
        }
        if (*v) return;
        s->order = negative ? -order : order;
        r->mask |= ORDER;
    } else if (!strcmp(key, "grid-column")) {
        if (*v++ != '1') return;
        while (space(*v)) v++;
        if (*v++ != '/') return;
        while (space(*v)) v++;
        s->full_row = !strcmp(v, "-1");
        r->mask |= SPAN;
    } else if (!strcmp(key, "gap") || !strcmp(key, "grid-gap")) {
        css_length_t row, col;
        if (!length(&v, &row)) return;
        while (space(*v)) v++;
        col = row;
        if (*v && (!length(&v, &col) || *v)) return;
        s->gap = col;
        s->row_gap = row;
        r->mask |= GAP;
    } else if (!strcmp(key, "border-collapse")) {
        s->collapse = !strcmp(v, "collapse");
        r->mask |= COLLAPSE;
    } else if (!strcmp(key, "font-family")) {
        s->mono = strstr(v, "monospace") || strstr(v, "courier");
        r->mask |= MONO;
    } else if (!strncmp(key, "border", 6))
        border(r, key, v);
    else if (!strcmp(key, "font"))
        font(r, v);
    else if (!strcmp(key, "list-style") || !strcmp(key, "list-style-type")) {
        s->no_marker = !strcmp(v, "none");
        r->mask |= MARKER;
    } else if (!strcmp(key, "float")) {
        s->floating = !strcmp(v, "right") ? CSS_END : !strcmp(v, "left") ? CSS_START + 1 : 0;
        r->mask |= FLOAT;
    } else if (!strcmp(key, "vertical-align")) {
        s->vertical = !strcmp(v, "middle") ? CSS_MIDDLE : !strcmp(v, "bottom") ? CSS_END : CSS_START;
        r->mask |= VERTICAL;
    } else if (!strcmp(key, "text-indent")) {
        s->offscreen = *v == '-' && strlen(v) >= 6 && strstr(v, "px");
        r->mask |= INDENT;
    } else if (!strcmp(key, "display")) {
        if (!strcmp(v, "block")) s->display = CSS_BLOCK;
        else if (!strcmp(v, "inline")) s->display = CSS_INLINE;
        else if (!strcmp(v, "inline-block")) s->display = CSS_INLINE;
        else if (!strcmp(v, "flex") || !strcmp(v, "inline-flex")) s->display = CSS_FLEX;
        else if (!strcmp(v, "grid") || !strcmp(v, "inline-grid")) s->display = CSS_GRID;
        else if (!strcmp(v, "none")) s->display = CSS_NONE;
        else return;
        r->mask |= DISPLAY;
    } else if (!strcmp(key, "grid-template-columns"))
        columns(r, v);
    else if (!strcmp(key, "margin") || !strcmp(key, "padding"))
        edges(r, v, *key == 'm');
    else if (!strncmp(key, "padding-", 8) || !strncmp(key, "margin-", 7)) {
        bool margin = *key == 'm';
        const char *side = key + (margin ? 7 : 8);
        int i = !strcmp(side, "top") ? 0 : !strcmp(side, "right") ? 1 :
                !strcmp(side, "bottom") ? 2 : !strcmp(side, "left") ? 3 : -1;
        css_length_t len;
        if (i < 0 || !length(&v, &len) || *v)
            return;
        (margin ? s->outer : s->inset)[i] = len;
        r->sides |= 1u << (i + (margin ? 4 : 0));
        r->mask |= margin ? MARGIN : PADDING;
    } else if (!strcmp(key, "flex-direction")) {
        s->column = !strcmp(v, "column");
        r->mask |= COLUMN;
    } else if (!strcmp(key, "flex-wrap")) {
        s->wrap = !strcmp(v, "wrap");
        r->mask |= WRAP;
    } else if (!strcmp(key, "flex-grow") || !strcmp(key, "flex")) {
        s->grow = *v >= '1' && *v <= '9' ? *v - '0' : !strcmp(v, "auto");
        r->mask |= GROW;
    } else if (!strcmp(key, "justify-content") || !strcmp(key, "align-items")) {
        int align = !strcmp(v, "center") ? CSS_MIDDLE : !strcmp(v, "space-between") ? CSS_BETWEEN :
            !strcmp(v, "space-around") || !strcmp(v, "space-evenly") ? CSS_AROUND :
            !strcmp(v, "flex-end") || !strcmp(v, "end") ? CSS_END :
            !strcmp(v, "stretch") ? CSS_STRETCH : CSS_START;
        if (*key == 'j') s->justify = align, r->mask |= JUSTIFY;
        else s->items = align, r->mask |= ITEMS;
    } else if (!strcmp(key, "text-align")) {
        if (!strcmp(v, "left")) s->align = CSS_LEFT;
        else if (!strcmp(v, "center")) s->align = CSS_CENTER;
        else if (!strcmp(v, "right")) s->align = CSS_RIGHT;
        else return;
        r->mask |= ALIGN;
    } else if (!strcmp(key, "font-weight")) {
        bool bold = !strcmp(v, "bold") || !strcmp(v, "600") || !strcmp(v, "700") || !strcmp(v, "800") || !strcmp(v, "900");
        if (!bold && strcmp(v, "normal") && strcmp(v, "400"))
            return;
        s->bold = bold;
        r->mask |= BOLD;
    } else if (!strcmp(key, "font-style") && (!strcmp(v, "italic") || !strcmp(v, "normal"))) {
        s->italic = *v == 'i';
        r->mask |= ITALIC;
    } else if (!strcmp(key, "text-decoration") && (!strcmp(v, "underline") || !strcmp(v, "none"))) {
        s->underline = *v == 'u';
        r->mask |= UNDERLINE;
    } else if (!strcmp(key, "white-space")) {
        s->pre = *v == 'p';
        s->nowrap = !strcmp(v, "nowrap");
        r->mask |= PRE;
    } else {
        css_length_t len;
        if (!length(&v, &len) || *v)
            return;
        if (!strcmp(key, "font-size")) {
            int size = css_pixels(len, 16, 16, 0, 0);
            if (size <= 0 || size > 255)
                return;
            s->size = size;
            r->mask |= SIZE;
        } else if (!strcmp(key, "line-height")) {
            int h = css_pixels(len, 16, 16, 0, 0);
            s->line = h > 255 ? 255 : h;
            r->mask |= LINE;
        } else if (!strcmp(key, "width")) s->width = len, r->mask |= WIDTH;
        else if (!strcmp(key, "max-width")) s->max_width = len, r->mask |= MAX_WIDTH;
        else if (!strcmp(key, "height")) s->height = len, r->mask |= HEIGHT;
        else if (!strcmp(key, "min-height")) s->min_height = len, r->mask |= MIN_HEIGHT;
    }
}

/* Ignore punctuation inside quotes, functions and nested at-rule blocks. */
static char *delimiter(char *s, char want)
{
    int depth = 0;
    char quote = 0;
    while (*s) {
        if (!quote && !depth && *s == want)
            break;
        if (*s == '\\' && s[1])
            s++;
        else if (quote) {
            if (*s == quote)
                quote = 0;
        } else if (*s == '\'' || *s == '"')
            quote = *s;
        else if (*s == '(' || *s == '{')
            depth++;
        else if (depth && (*s == ')' || *s == '}'))
            depth--;
        s++;
    }
    return s;
}

/* Borrow root declarations from the writable source until this parse ends. */
typedef struct {
    char *names[32], *values[32];
    unsigned count;
} variables_t;

static bool expand(char *out, size_t cap, char *v, const variables_t *vars)
{
    while (*v) {
        char *call = strstr(v, "var(");
        size_t n = call ? (size_t)(call - v) : strlen(v);
        if (n >= cap) return false;
        memcpy(out, v, n);
        cap -= n;
        out += n;
        if (!call) break;
        char *end = delimiter(call + 4, ')');
        if (!*end) return false;
        *end = 0;
        char *fallback = delimiter(call + 4, ',');
        const char *value = "";
        if (*fallback) {
            *fallback++ = 0;
            value = trim(fallback);
        }
        char *name = trim(call + 4);
        for (unsigned i = vars->count; i; i--)
            if (!strcmp(vars->names[i-1], name)) {
                value = vars->values[i-1];
                break;
            }
        n = strlen(value);
        if (n >= cap) return false;
        memcpy(out, value, n);
        out += n;
        cap -= n;
        v = end + 1;
    }
    *out = 0;
    return true;
}

static void declarations(css_rule_t *r, char *p, css_image_fn image, void *ctx, variables_t *vars)
{
    while (*p) {
        char *end = delimiter(p, ';');
        if (*end)
            *end++ = 0;
        char *value = strchr(p, ':');
        if (!value) {
            p = end;
            continue;
        }
        *value++ = 0;
        char *key = trim(p);
        value = trim(value);
        if (!strncmp(key, "--", 2)) {
            if (!r && vars->count < 32) {
                vars->names[vars->count] = key;
                vars->values[vars->count++] = value;
            } else if (r && strlen(key) < sizeof(r->paint_var)) {
                /* Keep one local paint override per selector, without retaining CSS. */
                css_style_t paint = {0};
                if (color(value, &paint.background) || gradient(&paint, value)) {
                    strcpy(r->paint_var, key);
                    r->paint_start = paint.background;
                    r->paint_end = paint.gradient ? paint.gradient_end : paint.background;
                    r->mask |= PAINT;
                }
            }
            p = end;
            continue;
        }
        char expanded[1024];
        if (!r) {
            p = end;
            continue;
        }
        if (!strcmp(key, "background") || !strcmp(key, "background-image")) {
            char *layer = value, *comma;
            while (*(comma = delimiter(layer, ',')))
                layer = trim(comma + 1);
            *r->background_var = 0;
            if (!strncmp(layer, "var(--", 6)) {
                size_t n = strcspn(layer + 4, ",) ");
                if (n < sizeof(r->background_var)) {
                    memcpy(r->background_var, layer + 4, n);
                    r->background_var[n] = 0;
                    r->mask |= PAINT;
                }
            }
        }
        if (vars && strstr(value, "var(")) {
            if (!expand(expanded, sizeof(expanded), value, vars)) {
                p = end;
                continue;
            }
            value = expanded;
        }
        for (char *q = key; *q; q++)
            *q = lower(*q);
        for (char *q = value; *q; q++) {
            *q = lower(*q);
            if (!strncmp(q, "url(", 4)) {
                char *close = strchr(q + 4, ')');
                if (!close) break;
                q = close;
            }
        }
        char *important = strstr(value, "!important");
        if (important)
            *important = 0;
        if (!strcmp(key, "background") || !strcmp(key, "background-image"))
            background(r, trim(value), image, ctx);
        else
            property(r, key, trim(value));
        p = end;
    }
}

static bool ident(char c)
{
    return (lower(c) >= 'a' && lower(c) <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
}

static bool selector(css_rule_t *r, char *s)
{
    if (!*s || strlen(s) >= sizeof(r->selector))
        return false;
    r->specificity = 0;
    const char *p = s;
    while (*p) {
        if (*p == '*')
            p++;
        else if (ident(*p)) {
            r->specificity++;
            while (ident(*p))
                p++;
        } else if (*p != '#' && *p != '.')
            return false;
        while (*p == '.' || *p == '#') {
            r->specificity += *p++ == '#' ? 4096 : 64;
            if (!ident(*p))
                return false;
            while (ident(*p))
                p++;
        }
        if (*p && !space(*p))
            return false;
        while (space(*p))
            p++;
    }
    strcpy(r->selector, s);
    return true;
}

static bool width_query(char *query, css_rule_t *rule)
{
    char *s = trim(query);
    if (!strncmp(s, "screen and", 10))
        s = trim(s + 10);
    if (*s != '(') return false;
    size_t n = strlen(++s);
    if (!n || s[n-1] != ')') return false;
    s[n-1] = 0;
    char *p = s;
    for (char *q = s; *q; q++)
        if (!space(*q)) *p++ = lower(*q);
    *p = 0;
    bool min = !strncmp(s, "min-width:", 10);
    if (min || !strncmp(s, "max-width:", 10))
        s += 10;
    else {
        min = !strncmp(s, "width>=", 7);
        if (!min && strncmp(s, "width<=", 7)) return false;
        s += 7;
    }
    const char *value = s;
    css_length_t len;
    if (!length(&value, &len) || *value || (len.unit != CSS_PX && len.unit != CSS_EM))
        return false;
    int px = css_pixels(len, 0, 16, 0, 0);
    if (px > 65535) return false;
    if (!min && !px) return false;
    rule->min_width = min ? px : 0;
    rule->max_width = min ? 65535 : px;
    return true;
}

static bool parse_rules(css_sheet_t *sheet, char *p, css_image_fn image, void *ctx,
                        variables_t *vars, const css_rule_t *media)
{
    while (*p) {
        char *open = delimiter(p, '{');
        if (!*open)
            break;
        *open++ = 0;
        char *end = delimiter(open, '}');
        if (*end)
            *end++ = 0;
        p = trim(p);
        css_rule_t rule = {0};
        if (*p == '@') {
            if (!media && !strncmp(p, "@media", 6) && width_query(p + 6, &rule) &&
                !parse_rules(sheet, open, image, ctx, vars, &rule))
                return false;
            p = end;
            continue;
        }
        if (media) {
            rule.min_width = media->min_width;
            rule.max_width = media->max_width;
        }
        bool root = !media && !strcmp(p, ":root");
        declarations(root ? NULL : &rule, open, image, ctx, vars);
        while (rule.mask && *p) {
            char *comma = strchr(p, ',');
            if (comma)
                *comma++ = 0;
            if (selector(&rule, trim(p))) {
                if (sheet->count >= sheet->capacity)
                    return false;
                unsigned i = sheet->count++;
                while (i && sheet->rules[i - 1].specificity > rule.specificity) {
                    sheet->rules[i] = sheet->rules[i - 1];
                    i--;
                }
                sheet->rules[i] = rule;
            }
            if (!comma)
                break;
            p = comma;
        }
        p = end;
    }
    return true;
}

bool css_parse_images(css_sheet_t *sheet, char *p, css_image_fn image, void *ctx)
{
    for (char *q = p; (q = strstr(q, "/*")); ) {
        char *end = strstr(q + 2, "*/");
        if (!end) {
            *q = 0;
            break;
        }
        memset(q, ' ', end + 2 - q);
        q = end + 2;
    }
    variables_t vars = {0};
    return parse_rules(sheet, p, image, ctx, &vars, NULL);
}

bool css_parse(css_sheet_t *sheet, char *p)
{
    return css_parse_images(sheet, p, NULL, NULL);
}

static bool compound(const char *p, const char *end, const css_element_t *e)
{
    if (*p == '*')
        p++;
    else if (ident(*p)) {
        const char *tag = e->tag;
        while (p < end && ident(*p))
            if (lower(*p++) != lower(*tag++))
                return false;
        if (*tag)
            return false;
    }
    while (p < end) {
        bool id = *p++ == '#';
        const char *start = p;
        while (p < end && ident(*p))
            p++;
        size_t n = p - start;
        if (id) {
            if (!e->id || strlen(e->id) != n || memcmp(e->id, start, n))
                return false;
        } else {
            const char *q = e->classes;
            if (!q)
                return false;
            for (;;) {
                while (space(*q))
                    q++;
                if (!*q)
                    return false;
                if (!strncmp(start, q, n) && (!q[n] || space(q[n])))
                    break;
                while (*q && !space(*q))
                    q++;
            }
        }
    }
    return true;
}

static bool matches(const char *s, const css_element_t *path, unsigned depth)
{
    const char *end = s + strlen(s);
    bool leaf = true;
    while (end > s) {
        const char *p = end;
        while (p > s && !space(p[-1]))
            p--;
        while (depth && !compound(p, end, &path[depth - 1])) {
            if (leaf)
                return false;
            depth--;
        }
        if (!depth)
            return false;
        depth--;
        leaf = false;
        end = p;
        while (end > s && space(end[-1]))
            end--;
    }
    return true;
}

static void merge(css_style_t *s, const css_rule_t *r)
{
    if (r->mask & COLOR) s->color = r->values.color;
    if (r->mask & BACKGROUND) {
        s->background = r->values.background;
        s->gradient = r->values.gradient;
        s->gradient_end = r->values.gradient_end;
    }
    if (r->mask & POSITION) {
        s->fixed_position = r->values.fixed_position;
        s->absolute = r->values.absolute;
    }
    if (r->mask & CLIP) s->clip_text = r->values.clip_text;
    if (r->mask & POINTER) s->inert = r->values.inert;
    if (r->mask & ORDER) s->order = r->values.order;
    if (r->mask & SPAN) s->full_row = r->values.full_row;
    if (r->mask & IMAGE) {
        s->image = r->values.image;
        s->pattern = r->values.pattern;
    }
    if (r->mask & LINE) s->line = r->values.line;
    if (r->mask & MONO) s->mono = r->values.mono;
    if (r->mask & COLLAPSE) s->collapse = r->values.collapse;
    if (r->mask & MARKER) s->no_marker = r->values.no_marker;
    if (r->mask & INDENT) s->offscreen = r->values.offscreen;
    if (r->mask & FLOAT) s->floating = r->values.floating;
    if (r->mask & VERTICAL) s->vertical = r->values.vertical;
    if (r->mask & MARGIN) s->margin_set = true;
    if (r->mask & BORDER) {
        for (unsigned i = 0; i < 4; i++)
            if (r->borders & (1u << i)) {
                s->border[i] = r->values.border[i];
                s->border_color[i] = r->values.border_color[i];
            }
        s->dotted = (s->dotted & ~r->borders) | (r->values.dotted & r->borders);
    }
    if (r->mask & DISPLAY) s->display = r->values.display;
    if (r->mask & ALIGN) s->align = r->values.align;
    if (r->mask & SIZE) s->size = r->values.size;
    if ((r->sides & 0xf0) == 0xf0) {
        s->margin = r->values.margin;
        s->auto_margin = r->values.auto_margin;
    }
    if ((r->sides & 0x0f) == 0x0f)
        s->padding = r->values.padding;
    if (r->sides)
        for (unsigned i = 0; i < 4; i++) {
            if (r->sides & (1u << i)) s->inset[i] = r->values.inset[i];
            if (r->sides & (16u << i)) s->outer[i] = r->values.outer[i];
        }
    if (r->mask & GRID) {
        s->columns = r->values.columns;
        s->min_track = r->values.min_track;
        memcpy(s->tracks, r->values.tracks, sizeof(s->tracks));
        memcpy(s->fixed, r->values.fixed, sizeof(s->fixed));
    }
    if (r->mask & WIDTH) s->width = r->values.width;
    if (r->mask & MAX_WIDTH) s->max_width = r->values.max_width;
    if (r->mask & HEIGHT) s->height = r->values.height;
    if (r->mask & MIN_HEIGHT) s->min_height = r->values.min_height;
    if (r->mask & GAP) s->gap = r->values.gap, s->row_gap = r->values.row_gap;
    if (r->mask & COLUMN) s->column = r->values.column;
    if (r->mask & WRAP) s->wrap = r->values.wrap;
    if (r->mask & GROW) s->grow = r->values.grow;
    if (r->mask & JUSTIFY) s->justify = r->values.justify;
    if (r->mask & ITEMS) s->items = r->values.items;
    if (r->mask & BOLD) s->bold = r->values.bold;
    if (r->mask & ITALIC) s->italic = r->values.italic;
    if (r->mask & UNDERLINE) s->underline = r->values.underline;
    if (r->mask & PRE) s->pre = r->values.pre, s->nowrap = r->values.nowrap;
}

void css_apply_viewport(const css_sheet_t *sheet, const css_element_t *path, unsigned depth,
                        char *inline_style, css_style_t *style, unsigned width)
{
    const char *ref = NULL;
    const css_rule_t *paint = NULL;
    for (unsigned i = 0; i < sheet->count; i++) {
        const css_rule_t *r = &sheet->rules[i];
        if ((r->min_width || r->max_width) &&
            (!width || width < r->min_width || width > r->max_width))
            continue;
        if (!matches(r->selector, path, depth)) continue;
        merge(style, r);
        if (r->mask & BACKGROUND || *r->background_var) ref = r->background_var;
        if (*r->paint_var) paint = r;
    }
    if (ref && *ref && paint && !strcmp(ref, paint->paint_var)) {
        style->background = paint->paint_start;
        style->gradient_end = paint->paint_end;
        style->gradient = paint->paint_start != paint->paint_end;
    }
    if (inline_style && *inline_style) {
        css_rule_t rule = {0};
        declarations(&rule, inline_style, NULL, NULL, NULL);
        merge(style, &rule);
    }
}

void css_apply(const css_sheet_t *sheet, const css_element_t *path, unsigned depth,
               char *inline_style, css_style_t *style)
{
    css_apply_viewport(sheet, path, depth, inline_style, style, 0);
}
