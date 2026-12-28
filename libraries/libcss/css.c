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
    if (*s == '#') {
        size_t n = strlen(++s);
        if (n != 3 && n != 6)
            return false;
        while (*s) {
            int d = *s >= '0' && *s <= '9' ? *s - '0' :
                    *s >= 'a' && *s <= 'f' ? *s - 'a' + 10 : -1;
            if (d < 0)
                return false;
            value = n == 3 ? value * 256 + d * 17 : value * 16 + d;
            s++;
        }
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
       MARGIN = 32, PADDING = 64, BOLD = 128, ITALIC = 256, UNDERLINE = 512, PRE = 1024 };

static void property(css_rule_t *r, const char *key, const char *v)
{
    css_style_t *s = &r->values;
    if (!strcmp(key, "color")) {
        if (color(v, &s->color))
            r->mask |= COLOR;
    } else if (!strcmp(key, "background") || !strcmp(key, "background-color")) {
        if (color(v, &s->background))
            r->mask |= BACKGROUND;
    } else if (!strcmp(key, "display")) {
        if (!strcmp(v, "block")) s->display = CSS_BLOCK;
        else if (!strcmp(v, "inline")) s->display = CSS_INLINE;
        else if (!strcmp(v, "none")) s->display = CSS_NONE;
        else return;
        r->mask |= DISPLAY;
    } else if (!strcmp(key, "text-align")) {
        if (!strcmp(v, "left")) s->align = CSS_LEFT;
        else if (!strcmp(v, "center")) s->align = CSS_CENTER;
        else if (!strcmp(v, "right")) s->align = CSS_RIGHT;
        else return;
        r->mask |= ALIGN;
    } else if (!strcmp(key, "font-weight")) {
        bool bold = !strcmp(v, "bold") || !strcmp(v, "700") || !strcmp(v, "800") || !strcmp(v, "900");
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
    } else if (!strcmp(key, "white-space") && (!strcmp(v, "pre") || !strcmp(v, "normal"))) {
        s->pre = *v == 'p';
        r->mask |= PRE;
    } else if (*v >= '0' && *v <= '9') {
        unsigned n = 0;
        while (*v >= '0' && *v <= '9') {
            n = n * 10 + *v++ - '0';
            if (n > 255)
                return;
        }
        if (strcmp(v, "px") && (n || *v))
            return;
        if (!strcmp(key, "font-size")) {
            s->size = n;
            r->mask |= SIZE;
        } else if (!strcmp(key, "margin")) {
            s->margin = n;
            r->mask |= MARGIN;
        } else if (!strcmp(key, "padding")) {
            s->padding = n;
            r->mask |= PADDING;
        }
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

static void declarations(css_rule_t *r, char *p)
{
    while (*p) {
        char *end = delimiter(p, ';');
        if (*end)
            *end++ = 0;
        for (char *q = p; *q; q++)
            *q = lower(*q);
        char *value = strchr(p, ':');
        if (value) {
            *value++ = 0;
            property(r, trim(p), trim(value));
        }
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

bool css_parse(css_sheet_t *sheet, char *p)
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
    while (*p) {
        char *open = delimiter(p, '{');
        if (!*open)
            break;
        *open++ = 0;
        char *end = delimiter(open, '}');
        if (*end)
            *end++ = 0;
        css_rule_t rule = {0};
        declarations(&rule, open);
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
    if (r->mask & BACKGROUND) s->background = r->values.background;
    if (r->mask & DISPLAY) s->display = r->values.display;
    if (r->mask & ALIGN) s->align = r->values.align;
    if (r->mask & SIZE) s->size = r->values.size;
    if (r->mask & MARGIN) s->margin = r->values.margin;
    if (r->mask & PADDING) s->padding = r->values.padding;
    if (r->mask & BOLD) s->bold = r->values.bold;
    if (r->mask & ITALIC) s->italic = r->values.italic;
    if (r->mask & UNDERLINE) s->underline = r->values.underline;
    if (r->mask & PRE) s->pre = r->values.pre;
}

void css_apply(const css_sheet_t *sheet, const css_element_t *path, unsigned depth,
               char *inline_style, css_style_t *style)
{
    for (unsigned i = 0; i < sheet->count; i++)
        if (matches(sheet->rules[i].selector, path, depth))
            merge(style, &sheet->rules[i]);
    if (inline_style) {
        css_rule_t rule = {0};
        declarations(&rule, inline_style);
        merge(style, &rule);
    }
}
