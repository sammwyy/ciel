#include <office.h>
#include <stdlib.h>
#include <string.h>
#include <xml.h>
#include <zip.h>

typedef struct {
    char name[48];
    office_style_t style;
    int page;
} named_t;

typedef struct {
    xml_parser_t xml;
    char scratch[8192];
    office_emit_fn emit;
    void *ctx;
    int format, parsing, body, root, seen_body, paragraph, run, text, list, cell, skip, page;
    unsigned depth, count;
    named_t styles[96], *def;
    office_style_t style[XML_MAX_DEPTH + 1];
    char tag[48];
} reader_t;

static const char *local(const char *name)
{
    const char *p = strchr(name, ':');
    return p ? p + 1 : name;
}

static void heading(office_style_t *s, const char *v)
{
    if (!strcmp(v, "Title") || !strncmp(v, "Heading", 7)) {
        s->points = *v == 'T' ? 24 : strchr(v, '1') ? 19 : 16;
        s->color = 0x234875;
        s->flags |= OFFICE_BOLD;
    }
    if (!strncmp(v, "ListBullet", 10) || !strncmp(v, "ListNumber", 10))
        s->flags |= OFFICE_BULLET;
}

static int event(reader_t *r, unsigned type, const char *text, unsigned bytes)
{
    office_style_t s = r->style[r->depth];
    if (r->page) {
        r->page = 0;
        if (r->emit(r->ctx, OFFICE_PAGE, s, NULL, 0))
            return 1;
    }
    return r->emit(r->ctx, type, s, text, bytes);
}

static int start(void *ctx, const char *name)
{
    reader_t *r = ctx;
    const char *tag = local(name);
    if (r->depth >= XML_MAX_DEPTH)
        return 1;
    r->depth++;
    r->style[r->depth] = r->style[r->depth - 1];
    if (r->skip)
        return 0;
    if (!strcmp(tag, "del") || !strcmp(tag, "annotation") || !strcmp(tag, "tracked-changes")) {
        r->skip = r->depth;
        return 0;
    }
    if (strlen(tag) >= sizeof(r->tag))
        tag = "";
    strcpy(r->tag, tag);
    int word = r->format == OFFICE_DOCX;
    if (r->depth == 1)
        r->root = !strcmp(tag, word ? "document" : "document-content");
    if (!word && !strcmp(tag, "style") && r->count < sizeof(r->styles) / sizeof(named_t))
        r->def = &r->styles[r->count++];
    if (!strcmp(tag, word ? "body" : "text") && !r->body) {
        r->body = r->depth;
        r->seen_body = 1;
    }
    if (!r->body)
        return 0;
    if (!strcmp(tag, "list-item"))
        r->list++;
    if (!strcmp(tag, word ? "tc" : "table-cell"))
        r->cell++;
    if (!strcmp(tag, "p") || (!word && !strcmp(tag, "h"))) {
        r->paragraph = r->depth;
        if (*tag == 'h')
            heading(&r->style[r->depth], "Heading1");
        if (r->list)
            r->style[r->depth].flags |= OFFICE_BULLET;
    }
    if (!r->paragraph)
        return 0;
    if (word && !strcmp(tag, "r"))
        r->run = r->depth;
    if (word && !strcmp(tag, "t"))
        r->text = r->depth;
    if (word && !strcmp(tag, "numPr"))
        r->style[r->paragraph].flags |= OFFICE_BULLET;
    if (r->run) {
        office_style_t *s = &r->style[r->run];
        if (!strcmp(tag, "b")) s->flags |= OFFICE_BOLD;
        if (!strcmp(tag, "i")) s->flags |= OFFICE_ITALIC;
        if (!strcmp(tag, "u")) s->flags |= OFFICE_UNDERLINE;
    }
    if (!strcmp(tag, "tab"))
        return event(r, OFFICE_TAB, NULL, 0);
    if (!strcmp(tag, "br"))
        r->page = 0;
    if (!strcmp(tag, "pageBreakBefore"))
        r->page = 1;
    return 0;
}

static int attribute(void *ctx, const char *name, const char *v, size_t len)
{
    reader_t *r = ctx;
    if (r->skip)
        return 0;
    const char *tag = r->tag, *key = local(name);
    if (r->paragraph && ((!strcmp(tag, "blip") && !strcmp(key, "embed")) ||
                         (!strcmp(tag, "image") && !strcmp(key, "href"))))
        return event(r, OFFICE_IMAGE, v, len);
    office_style_t *s = &r->style[r->run ? r->run : r->paragraph];
    if (r->format == OFFICE_ODT) {
        if (r->def) {
            if (!strcmp(key, "name") && len < sizeof(r->def->name))
                strcpy(r->def->name, v);
            s = &r->def->style;
            if (!strcmp(key, "parent-style-name")) heading(s, v);
            if (!strcmp(key, "font-weight") && !strcmp(v, "bold")) s->flags |= OFFICE_BOLD;
            if (!strcmp(key, "font-style") && !strcmp(v, "italic")) s->flags |= OFFICE_ITALIC;
            if (!strcmp(key, "text-underline-style") && strcmp(v, "none")) s->flags |= OFFICE_UNDERLINE;
            if (!strcmp(key, "break-before") && !strcmp(v, "page")) r->def->page = 1;
        } else if (r->paragraph && !strcmp(key, "style-name")) {
            s = &r->style[r->depth];
            heading(s, v);
            for (unsigned i = 0; i < r->count; i++) {
                named_t *n = &r->styles[i];
                if (strcmp(n->name, v))
                    continue;
                s->flags |= n->style.flags;
                if (n->style.points) s->points = n->style.points;
                if (n->style.color) s->color = n->style.color;
                if (n->style.align) s->align = n->style.align;
                if (n->page) r->page = 1;
            }
        } else
            return 0;
    } else {
        if (!r->paragraph)
            return 0;
        if (!strcmp(tag, "br") && !strcmp(key, "type") && !strcmp(v, "page"))
            r->page = 1;
        if (strcmp(key, "val"))
            return 0;
        if (!strcmp(tag, "pStyle")) heading(s, v);
        if (!strcmp(v, "0") || !strcmp(v, "false") || !strcmp(v, "none")) {
            if (!strcmp(tag, "b")) s->flags &= ~OFFICE_BOLD;
            if (!strcmp(tag, "i")) s->flags &= ~OFFICE_ITALIC;
            if (!strcmp(tag, "u")) s->flags &= ~OFFICE_UNDERLINE;
        }
        key = tag;
    }
    if (!strcmp(key, "sz") || !strcmp(key, "font-size")) {
        unsigned size = strtoul(v, NULL, 10);
        if (r->format == OFFICE_DOCX)
            size /= 2;
        if (size >= 6 && size <= 72)
            s->points = size;
    } else if (!strcmp(key, "color")) {
        if (*v == '#') v++;
        if (strlen(v) == 6 && strspn(v, "0123456789abcdefABCDEF") == 6)
            s->color = strtoul(v, NULL, 16);
    } else if (!strcmp(key, "jc") || !strcmp(key, "text-align"))
        s->align = !strcmp(v, "center") ? OFFICE_CENTER :
                   (!strcmp(v, "right") || !strcmp(v, "end")) ? OFFICE_RIGHT : OFFICE_LEFT;
    return 0;
}

static int end(void *ctx, const char *name)
{
    reader_t *r = ctx;
    const char *tag = local(name);
    int rc = 0;
    if (r->skip) {
        if (r->skip == (int)r->depth)
            r->skip = 0;
    } else {
        if (!strcmp(tag, "style")) r->def = NULL;
        if (r->paragraph && (!strcmp(tag, "br") || !strcmp(tag, "line-break") || !strcmp(tag, "cr"))) {
            if (r->page) {
                r->page = 0;
                rc = event(r, OFFICE_PAGE, NULL, 0);
            } else
                rc = event(r, OFFICE_BREAK, NULL, 0);
        } else if (r->paragraph && !strcmp(tag, "s"))
            rc = event(r, OFFICE_TEXT, " ", 1);
        else if (r->paragraph == (int)r->depth) {
            if (!r->cell)
                rc = event(r, OFFICE_PARAGRAPH, NULL, 0);
            r->paragraph = 0;
        } else if (r->cell && (!strcmp(tag, "tc") || !strcmp(tag, "table-cell"))) {
            r->cell--;
            rc = event(r, OFFICE_TAB, NULL, 0);
        } else if (r->body && (!strcmp(tag, "tr") || !strcmp(tag, "table-row")))
            rc = event(r, OFFICE_PARAGRAPH, NULL, 0);
        if (!strcmp(tag, "list-item") && r->list) r->list--;
        if (r->text == (int)r->depth) r->text = 0;
        if (r->run == (int)r->depth) r->run = 0;
        if (r->body == (int)r->depth) r->body = 0;
    }
    r->depth--;
    return rc;
}

static int text(void *ctx, const char *data, size_t len)
{
    reader_t *r = ctx;
    if (!r->skip && r->paragraph && (r->text || r->format == OFFICE_ODT))
        return event(r, OFFICE_TEXT, data, len);
    return 0;
}

static int member(void *ctx, const char *path, uint32_t size, int dir)
{
    reader_t *r = ctx;
    int type = !strcmp(path, "word/document.xml") ? OFFICE_DOCX :
               !strcmp(path, "content.xml") ? OFFICE_ODT : 0;
    r->parsing = type && !dir;
    if (!r->parsing)
        return 0;
    if (r->format || !size || size > 8 * 1024 * 1024)
        return -1;
    r->format = type;
    return 0;
}

static int block(void *ctx, const void *data, unsigned size)
{
    reader_t *r = ctx;
    return r->parsing ? xml_feed(&r->xml, data, size) : 0;
}

int office_read(int fd, office_emit_fn emit, void *ctx)
{
    if (fd < 0 || !emit)
        return -1;
    reader_t *r = calloc(1, sizeof(*r));
    if (!r)
        return -1;
    r->ctx = ctx;
    r->emit = emit;
    r->style[0] = (office_style_t){0x202433, 12, 0, OFFICE_LEFT};
    xml_parser_init(&r->xml, (xml_handler_t){r, start, attribute, end, text},
                    r->scratch, sizeof(r->scratch));
    int rc = zip_read(fd, 2048, 32 * 1024 * 1024, (archive_sink_t){r, member, block}, NULL);
    int type = !rc && !xml_finish(&r->xml) && r->root && r->seen_body ? r->format : -1;
    free(r);
    return type;
}
