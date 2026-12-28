#include <html.h>
#include <stdint.h>
#include <string.h>

static int lower(int c)
{
    return c >= 'A' && c <= 'Z' ? c + 32 : c;
}

static bool space(char c)
{
    return c == ' ' || (c >= '\t' && c <= '\r');
}

static bool matches(const char *p, const char *key, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (!p[i] || !key[i] || lower(p[i]) != lower(key[i]))
            return false;
    return !key[n];
}

static const char *tag_end(const char *p)
{
    char quote = 0;
    for (; *p; p++) {
        if (quote) {
            if (*p == quote)
                quote = 0;
        } else if (*p == '"' || *p == '\'')
            quote = *p;
        else if (*p == '>')
            break;
    }
    return p;
}

static bool void_element(const char *tag)
{
    static const char *const names[] = {"area", "base", "br", "col", "embed", "hr", "img",
        "input", "link", "meta", "param", "source", "track", "wbr", NULL};
    for (int i = 0; names[i]; i++)
        if (!strcmp(names[i], tag))
            return true;
    return false;
}

bool html_next(const char **cursor, html_token_t *t)
{
    const char *p = *cursor;
    *t = (html_token_t){0};
    while (*p) {
        if (!strncmp(p, "<!--", 4)) {
            const char *end = strstr(p + 4, "-->");
            p = end ? end + 3 : p + strlen(p);
            continue;
        }
        if (*p == '<' && (p[1] == '!' || p[1] == '?')) {
            p = tag_end(p + 2);
            p += *p != 0;
            continue;
        }
        bool close = *p == '<' && p[1] == '/';
        if (*p != '<' || lower(p[1 + close]) < 'a' || lower(p[1 + close]) > 'z') {
            const char *start = p++;
            while (*p && *p != '<')
                p++;
            t->kind = HTML_TEXT;
            t->text = (html_span_t){start, p - start};
            *cursor = p;
            return true;
        }
        p += 1 + close;
        const char *name = p;
        while (*p && !space(*p) && *p != '/' && *p != '>')
            p++;
        size_t n = p - name;
        const char *end = tag_end(p);
        if (n >= sizeof(t->tag)) {
            p = end + (*end != 0);
            continue;
        }
        for (size_t i = 0; i < n; i++)
            t->tag[i] = lower(name[i]);
        t->kind = close ? HTML_END : HTML_START;
        t->attributes = (html_span_t){p, end - p};
        t->empty = !close && void_element(t->tag);
        p = end + (*end != 0);
        if (!close && (!strcmp(t->tag, "script") || !strcmp(t->tag, "style") ||
                       !strcmp(t->tag, "title") || !strcmp(t->tag, "textarea"))) {
            t->kind = HTML_RAW;
            const char *start = p;
            while (*p) {
                if (*p == '<' && p[1] == '/' && matches(p + 2, t->tag, n) &&
                    (space(p[n + 2]) || p[n + 2] == '>' || p[n + 2] == '/'))
                    break;
                p++;
            }
            t->text = (html_span_t){start, p - start};
            p = tag_end(p);
            p += *p != 0;
        }
        *cursor = p;
        return true;
    }
    *cursor = p;
    return false;
}

static unsigned entity(const char *s, size_t n)
{
    static const struct { const char *name; unsigned value; } names[] = {
        {"lt", '<'}, {"gt", '>'}, {"amp", '&'}, {"quot", '"'}, {"apos", '\''},
        {"nbsp", 160}, {"copy", 169}, {"reg", 174}, {"hellip", 8230},
        {"laquo", 171}, {"raquo", 187}, {"times", 215}, {"divide", 247},
        {"deg", 176}, {"plusmn", 177}, {"pound", 163}, {"euro", 8364},
        {"mdash", 8212}, {"ndash", 8211}, {"bull", 8226}, {"middot", 183},
        {"lsquo", 8216}, {"rsquo", 8217}, {"ldquo", 8220}, {"rdquo", 8221}
    };
    if (n && *s == '#') {
        unsigned base = n > 1 && lower(s[1]) == 'x' ? 16 : 10;
        unsigned value = 0;
        for (size_t i = base == 16 ? 2 : 1; i < n; i++) {
            int c = lower(s[i]);
            unsigned d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : 16;
            if (d >= base || (value = value * base + d) > 0x10ffff)
                return 0;
        }
        return value >= 0xd800 && value <= 0xdfff ? 0 : value;
    }
    for (unsigned i = 0; i < sizeof(names) / sizeof(*names); i++)
        if (matches(s, names[i].name, n))
            return names[i].value;
    return 0;
}

bool html_decode(html_span_t span, char *out, size_t cap)
{
    if (!cap)
        return false;
    size_t used = 0;
    for (size_t i = 0; i < span.size; i++) {
        unsigned v = 0;
        if (span.data[i] == '&') {
            size_t j = i + 1;
            while (j < span.size && j - i <= 12 && span.data[j] != ';')
                j++;
            if (j < span.size && span.data[j] == ';' &&
                (v = entity(span.data + i + 1, j - i - 1)))
                i = j;
        }
        unsigned bytes = v < 128 ? 1 : v < 2048 ? 2 : v < 65536 ? 3 : 4;
        if (bytes >= cap - used) {
            *out = 0;
            return false;
        }
        if (bytes == 1)
            out[used++] = v ? (char)v : span.data[i];
        else {
            for (unsigned k = bytes - 1; k; k--, v >>= 6)
                out[used + k] = 128 | (v & 63);
            out[used] = (bytes == 2 ? 192 : bytes == 3 ? 224 : 240) | v;
            used += bytes;
        }
    }
    out[used] = 0;
    return true;
}

bool html_attribute(const html_token_t *t, const char *key, char *out, size_t cap)
{
    if (!cap)
        return false;
    *out = 0;
    if (!t->attributes.size)
        return false;
    const char *p = t->attributes.data, *end = p + t->attributes.size;
    while (p < end) {
        if (space(*p) || *p == '/' || *p == '=') {
            p++;
            continue;
        }
        const char *name = p;
        while (p < end && !space(*p) && *p != '=' && *p != '/')
            p++;
        bool found = matches(name, key, p - name);
        while (p < end && space(*p))
            p++;
        html_span_t value = {p, 0};
        if (p < end && *p == '=') {
            p++;
            while (p < end && space(*p))
                p++;
            char quote = p < end && (*p == '\'' || *p == '"') ? *p++ : 0;
            value.data = p;
            while (p < end && (quote ? *p != quote : !space(*p)))
                p++;
            value.size = p - value.data;
            if (quote && p < end)
                p++;
        }
        if (found)
            return html_decode(value, out, cap);
    }
    return false;
}
