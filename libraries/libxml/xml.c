#include <string.h>
#include <xml.h>

enum {
    ST_TEXT, ST_LT, ST_START_NAME, ST_TAG_SPACE, ST_ATTR_NAME,
    ST_ATTR_EQ, ST_ATTR_QUOTE, ST_ATTR_VAL, ST_EMPTY_CLOSE,
    ST_END_NAME, ST_END_SPACE, ST_BANG, ST_COMMENT_START,
    ST_COMMENT, ST_COMMENT_D1, ST_COMMENT_D2, ST_CDATA_HEAD,
    ST_CDATA, ST_PI_TARGET, ST_PI_BODY, ST_PI_Q, ST_ENTITY,
};

static int is_xml_ws(unsigned char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static int is_name_start(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           c == '_' || c == ':' || c >= 0x80u;
}

static int is_name_char(unsigned char c)
{
    return is_name_start(c) || (c >= '0' && c <= '9') || c == '-' || c == '.';
}

static int is_xml_char(uint32_t cp)
{
    return cp == 0x9u || cp == 0xau || cp == 0xdu ||
           (cp >= 0x20u && cp <= 0xd7ffu) ||
           (cp >= 0xe000u && cp <= 0xfffdu) ||
           (cp >= 0x10000u && cp <= 0x10ffffu);
}

static int fail(ciel_xml_parser_t *p, int err)
{
    p->error = err;
    return err;
}

static int flush_text(ciel_xml_parser_t *p)
{
    if (!p->tok_len)
        return CIEL_XML_OK;
    char *buf = p->scratch + p->stack_top;
    buf[p->tok_len] = 0;
    size_t len = p->tok_len;
    p->tok_len = 0;
    if (p->handler.text && p->handler.text(p->handler.ctx, buf, len))
        return fail(p, CIEL_XML_ERR_ABORT);
    return CIEL_XML_OK;
}

static int tok_push(ciel_xml_parser_t *p, char c, int stream_text)
{
    size_t base = p->state == ST_ATTR_VAL ? p->attr_off : p->stack_top;
    if (base + p->tok_len + 1 >= p->cap) {
        if (stream_text && p->tok_len) {
            if (flush_text(p))
                return p->error;
        }
        if (base + p->tok_len + 1 >= p->cap)
            return fail(p, CIEL_XML_ERR_OVERFLOW);
    }
    p->scratch[base + p->tok_len++] = c;
    return CIEL_XML_OK;
}

static int tok_utf8(ciel_xml_parser_t *p, uint32_t cp, int stream_text)
{
    if (cp <= 0x7fu)
        return tok_push(p, (char)cp, stream_text);
    char tmp[4];
    unsigned n = 0;
    if (cp <= 0x7ffu) {
        tmp[n++] = (char)(0xc0u | (cp >> 6));
        tmp[n++] = (char)(0x80u | (cp & 0x3fu));
    } else if (cp <= 0xffffu) {
        tmp[n++] = (char)(0xe0u | (cp >> 12));
        tmp[n++] = (char)(0x80u | ((cp >> 6) & 0x3fu));
        tmp[n++] = (char)(0x80u | (cp & 0x3fu));
    } else {
        tmp[n++] = (char)(0xf0u | (cp >> 18));
        tmp[n++] = (char)(0x80u | ((cp >> 12) & 0x3fu));
        tmp[n++] = (char)(0x80u | ((cp >> 6) & 0x3fu));
        tmp[n++] = (char)(0x80u | (cp & 0x3fu));
    }
    /* Avoid splitting a UTF-8 sequence across text flushes. */
    size_t base = p->state == ST_ATTR_VAL ? p->attr_off : p->stack_top;
    if (stream_text && base + p->tok_len + n >= p->cap && p->tok_len)
        if (flush_text(p))
            return p->error;
    for (unsigned i = 0; i < n; i++)
        if (tok_push(p, tmp[i], 0))
            return p->error;
    return CIEL_XML_OK;
}

static int push_element(ciel_xml_parser_t *p)
{
    if (!p->tok_len)
        return fail(p, CIEL_XML_ERR_SYNTAX);
    if (!p->depth) {
        if (p->saw_root)
            return fail(p, CIEL_XML_ERR_SYNTAX);
        p->saw_root = 1;
    }
    if (p->depth >= CIEL_XML_MAX_DEPTH)
        return fail(p, CIEL_XML_ERR_DEPTH);
    if (p->stack_top > UINT16_MAX || p->tok_len > UINT16_MAX ||
        p->stack_top + p->tok_len + 1 >= p->cap)
        return fail(p, CIEL_XML_ERR_OVERFLOW);
    size_t off = p->stack_top;
    size_t len = p->tok_len;
    p->scratch[off + len] = 0;
    p->frame_off[p->depth] = (uint16_t)off;
    p->frame_len[p->depth] = (uint16_t)len;
    p->depth++;
    p->stack_top = off + len + 1;
    p->tok_len = 0;
    if (p->handler.start_element &&
        p->handler.start_element(p->handler.ctx, p->scratch + off))
        return fail(p, CIEL_XML_ERR_ABORT);
    return CIEL_XML_OK;
}

static int pop_element(ciel_xml_parser_t *p, int check_name)
{
    if (!p->depth)
        return fail(p, CIEL_XML_ERR_MISMATCH);
    uint8_t top = (uint8_t)(p->depth - 1u);
    size_t off = p->frame_off[top];
    size_t len = p->frame_len[top];
    if (check_name) {
        if (p->tok_len != len ||
            memcmp(p->scratch + off, p->scratch + p->stack_top, len))
            return fail(p, CIEL_XML_ERR_MISMATCH);
    }
    p->depth = top;
    p->stack_top = off;
    p->tok_len = 0;
    if (p->handler.end_element &&
        p->handler.end_element(p->handler.ctx, p->scratch + off))
        return fail(p, CIEL_XML_ERR_ABORT);
    return CIEL_XML_OK;
}

static int resolve_entity(ciel_xml_parser_t *p)
{
    p->ent[p->ent_len] = 0;
    uint32_t cp = 0;
    if (p->ent_len >= 2 && p->ent[0] == '#') {
        unsigned i = 1;
        unsigned base = 10;
        if (p->ent[1] == 'x') {
            base = 16;
            i = 2;
        }
        if (i >= p->ent_len)
            return fail(p, CIEL_XML_ERR_SYNTAX);
        for (; i < p->ent_len; i++) {
            unsigned char c = (unsigned char)p->ent[i];
            unsigned d;
            if (c >= '0' && c <= '9') d = (unsigned)(c - '0');
            else if (base == 16 && c >= 'a' && c <= 'f') d = (unsigned)(c - 'a' + 10);
            else if (base == 16 && c >= 'A' && c <= 'F') d = (unsigned)(c - 'A' + 10);
            else return fail(p, CIEL_XML_ERR_SYNTAX);
            if (cp > 0x10ffffu)
                return fail(p, CIEL_XML_ERR_SYNTAX);
            cp = cp * base + d;
        }
        if (!is_xml_char(cp))
            return fail(p, CIEL_XML_ERR_SYNTAX);
    } else if (!strcmp(p->ent, "amp")) cp = '&';
    else if (!strcmp(p->ent, "lt")) cp = '<';
    else if (!strcmp(p->ent, "gt")) cp = '>';
    else if (!strcmp(p->ent, "quot")) cp = '"';
    else if (!strcmp(p->ent, "apos")) cp = '\'';
    else return fail(p, CIEL_XML_ERR_SYNTAX);

    int is_text = p->ret_state == ST_TEXT;
    p->state = p->ret_state;
    return tok_utf8(p, cp, is_text);
}

static int validate_utf8_byte(ciel_xml_parser_t *p, unsigned char c)
{
    if (p->utf8_need) {
        if ((c & 0xc0u) != 0x80u)
            return fail(p, CIEL_XML_ERR_SYNTAX);
        p->utf8_cp = (p->utf8_cp << 6) | (c & 0x3fu);
        if (--p->utf8_need == 0) {
            if (p->utf8_cp < p->utf8_min || !is_xml_char(p->utf8_cp))
                return fail(p, CIEL_XML_ERR_SYNTAX);
        }
        return CIEL_XML_OK;
    }
    if (c < 0x80u) {
        if (!is_xml_char(c))
            return fail(p, CIEL_XML_ERR_SYNTAX);
        return CIEL_XML_OK;
    }
    if ((c & 0xe0u) == 0xc0u) { p->utf8_need = 1; p->utf8_cp = c & 0x1fu; p->utf8_min = 0x80u; }
    else if ((c & 0xf0u) == 0xe0u) { p->utf8_need = 2; p->utf8_cp = c & 0x0fu; p->utf8_min = 0x800u; }
    else if ((c & 0xf8u) == 0xf0u) { p->utf8_need = 3; p->utf8_cp = c & 0x07u; p->utf8_min = 0x10000u; }
    else return fail(p, CIEL_XML_ERR_SYNTAX);
    return CIEL_XML_OK;
}

static int step_byte(ciel_xml_parser_t *p, unsigned char c)
{
    /* XML 1.0 line ending normalization: CRLF and CR -> LF. */
    if (p->saw_cr) {
        p->saw_cr = 0;
        if (c == '\n')
            return CIEL_XML_OK;
    }
    if (c == '\r') {
        p->saw_cr = 1;
        c = '\n';
    }
    int in_utf8 = p->utf8_need != 0;
    if (validate_utf8_byte(p, c))
        return p->error;

    switch (p->state) {
    case ST_TEXT:
        if (!p->depth) {
            if (c == '<') {
                p->state = ST_LT;
                return CIEL_XML_OK;
            }
            if (is_xml_ws(c)) {
                p->has_prolog = 1;
                return CIEL_XML_OK;
            }
            return fail(p, CIEL_XML_ERR_SYNTAX);
        }
        if (c == '<') {
            p->cdata_end = 0;
            if (flush_text(p))
                return p->error;
            p->state = ST_LT;
            return CIEL_XML_OK;
        }
        if (c == '&') {
            p->cdata_end = 0;
            p->ret_state = ST_TEXT;
            p->ent_len = 0;
            p->state = ST_ENTITY;
            return CIEL_XML_OK;
        }
        if (c == ']') {
            if (p->cdata_end < 2)
                p->cdata_end++;
        } else if (c == '>' && p->cdata_end == 2) {
            return fail(p, CIEL_XML_ERR_SYNTAX);
        } else {
            p->cdata_end = 0;
        }
        /* Keep UTF-8 multi-byte sequences intact when flushing text. */
        if (!in_utf8 && p->utf8_need && p->stack_top + p->tok_len + p->utf8_need + 1 >= p->cap && p->tok_len)
            if (flush_text(p))
                return p->error;
        return tok_push(p, (char)c, !in_utf8 && !p->utf8_need);

    case ST_LT:
        if (c == '?') {
            p->tok_len = 0;
            p->state = ST_PI_TARGET;
            return CIEL_XML_OK;
        }
        p->has_prolog = 1;
        if (c == '/') {
            if (!p->depth)
                return fail(p, CIEL_XML_ERR_MISMATCH);
            p->tok_len = 0;
            p->state = ST_END_NAME;
            return CIEL_XML_OK;
        }
        if (c == '!') {
            p->state = ST_BANG;
            return CIEL_XML_OK;
        }
        if (is_name_start(c)) {
            p->tok_len = 0;
            p->state = ST_START_NAME;
            return tok_push(p, (char)c, 0);
        }
        return fail(p, CIEL_XML_ERR_SYNTAX);

    case ST_START_NAME:
        if (is_name_char(c))
            return tok_push(p, (char)c, 0);
        if (c == '>') {
            if (push_element(p))
                return p->error;
            p->state = ST_TEXT;
            return CIEL_XML_OK;
        }
        if (c == '/') {
            if (push_element(p))
                return p->error;
            p->state = ST_EMPTY_CLOSE;
            return CIEL_XML_OK;
        }
        if (is_xml_ws(c)) {
            if (push_element(p))
                return p->error;
            p->state = ST_TAG_SPACE;
            return CIEL_XML_OK;
        }
        return fail(p, CIEL_XML_ERR_SYNTAX);

    case ST_TAG_SPACE:
        if (is_xml_ws(c))
            return CIEL_XML_OK;
        if (c == '>') {
            p->state = ST_TEXT;
            return CIEL_XML_OK;
        }
        if (c == '/') {
            p->state = ST_EMPTY_CLOSE;
            return CIEL_XML_OK;
        }
        if (is_name_start(c)) {
            p->tok_len = 0;
            p->state = ST_ATTR_NAME;
            return tok_push(p, (char)c, 0);
        }
        return fail(p, CIEL_XML_ERR_SYNTAX);

    case ST_ATTR_NAME:
        if (is_name_char(c))
            return tok_push(p, (char)c, 0);
        if (c == '=' || is_xml_ws(c)) {
            if (p->stack_top + p->tok_len + 1 >= p->cap)
                return fail(p, CIEL_XML_ERR_OVERFLOW);
            p->scratch[p->stack_top + p->tok_len] = 0;
            p->attr_off = p->stack_top + p->tok_len + 1;
            p->tok_len = 0;
            p->state = c == '=' ? ST_ATTR_QUOTE : ST_ATTR_EQ;
            return CIEL_XML_OK;
        }
        return fail(p, CIEL_XML_ERR_SYNTAX);

    case ST_ATTR_EQ:
        if (is_xml_ws(c))
            return CIEL_XML_OK;
        if (c == '=') {
            p->state = ST_ATTR_QUOTE;
            return CIEL_XML_OK;
        }
        return fail(p, CIEL_XML_ERR_SYNTAX);

    case ST_ATTR_QUOTE:
        if (is_xml_ws(c))
            return CIEL_XML_OK;
        if (c == '"' || c == '\'') {
            p->quote = c;
            p->tok_len = 0;
            p->state = ST_ATTR_VAL;
            return CIEL_XML_OK;
        }
        return fail(p, CIEL_XML_ERR_SYNTAX);

    case ST_ATTR_VAL:
        if (c == p->quote) {
            char *name = p->scratch + p->stack_top;
            char *val = p->scratch + p->attr_off;
            val[p->tok_len] = 0;
            size_t len = p->tok_len;
            p->tok_len = 0;
            p->state = ST_TAG_SPACE;
            if (p->handler.attribute &&
                p->handler.attribute(p->handler.ctx, name, val, len))
                return fail(p, CIEL_XML_ERR_ABORT);
            return CIEL_XML_OK;
        }
        if (c == '<')
            return fail(p, CIEL_XML_ERR_SYNTAX);
        if (c == '&') {
            p->ret_state = ST_ATTR_VAL;
            p->ent_len = 0;
            p->state = ST_ENTITY;
            return CIEL_XML_OK;
        }
        if (c == '\t' || c == '\n')
            c = ' ';
        return tok_push(p, (char)c, 0);

    case ST_EMPTY_CLOSE:
        if (c != '>')
            return fail(p, CIEL_XML_ERR_SYNTAX);
        if (pop_element(p, 0))
            return p->error;
        p->state = ST_TEXT;
        return CIEL_XML_OK;

    case ST_END_NAME:
        if (!p->tok_len) {
            if (!is_name_start(c))
                return fail(p, CIEL_XML_ERR_SYNTAX);
            return tok_push(p, (char)c, 0);
        }
        if (is_name_char(c))
            return tok_push(p, (char)c, 0);
        if (c == '>') {
            if (pop_element(p, 1))
                return p->error;
            p->state = ST_TEXT;
            return CIEL_XML_OK;
        }
        if (is_xml_ws(c)) {
            p->state = ST_END_SPACE;
            return CIEL_XML_OK;
        }
        return fail(p, CIEL_XML_ERR_SYNTAX);

    case ST_END_SPACE:
        if (is_xml_ws(c))
            return CIEL_XML_OK;
        if (c == '>') {
            if (pop_element(p, 1))
                return p->error;
            p->state = ST_TEXT;
            return CIEL_XML_OK;
        }
        return fail(p, CIEL_XML_ERR_SYNTAX);

    case ST_BANG:
        if (c == '-') {
            p->state = ST_COMMENT_START;
            return CIEL_XML_OK;
        }
        if (c == '[') {
            if (!p->depth)
                return fail(p, CIEL_XML_ERR_SYNTAX);
            p->sub = 0;
            p->state = ST_CDATA_HEAD;
            return CIEL_XML_OK;
        }
        if (c == 'D' || c == 'E' || c == 'A' || c == 'N')
            return fail(p, CIEL_XML_ERR_DTD);
        return fail(p, CIEL_XML_ERR_SYNTAX);

    case ST_COMMENT_START:
        if (c != '-')
            return fail(p, CIEL_XML_ERR_SYNTAX);
        p->state = ST_COMMENT;
        return CIEL_XML_OK;

    case ST_COMMENT:
        if (c == '-')
            p->state = ST_COMMENT_D1;
        return CIEL_XML_OK;

    case ST_COMMENT_D1:
        p->state = c == '-' ? ST_COMMENT_D2 : ST_COMMENT;
        return CIEL_XML_OK;

    case ST_COMMENT_D2:
        if (c == '>') {
            p->state = ST_TEXT;
            return CIEL_XML_OK;
        }
        return fail(p, CIEL_XML_ERR_SYNTAX);

    case ST_CDATA_HEAD: {
        static const char CDATA_TAG[] = "CDATA[";
        if ((char)c != CDATA_TAG[p->sub])
            return fail(p, CIEL_XML_ERR_SYNTAX);
        if (++p->sub == 6) {
            p->cdata_end = 0;
            p->tok_len = 0;
            p->state = ST_CDATA;
        }
        return CIEL_XML_OK;
    }

    case ST_CDATA:
        if (c == ']') {
            if (p->cdata_end == 2) {
                if (tok_push(p, ']', 1))
                    return p->error;
            } else {
                p->cdata_end++;
            }
            return CIEL_XML_OK;
        }
        if (c == '>' && p->cdata_end == 2) {
            p->cdata_end = 0;
            if (flush_text(p))
                return p->error;
            p->state = ST_TEXT;
            return CIEL_XML_OK;
        }
        while (p->cdata_end) {
            p->cdata_end--;
            if (tok_push(p, ']', 1))
                return p->error;
        }
        if (!in_utf8 && p->utf8_need && p->stack_top + p->tok_len + p->utf8_need + 1 >= p->cap && p->tok_len)
            if (flush_text(p))
                return p->error;
        return tok_push(p, (char)c, !in_utf8 && !p->utf8_need);

    case ST_PI_TARGET:
        if (!p->tok_len) {
            if (!is_name_start(c))
                return fail(p, CIEL_XML_ERR_SYNTAX);
            return tok_push(p, (char)c, 0);
        }
        if (is_name_char(c))
            return tok_push(p, (char)c, 0);
        if (c == '?' || is_xml_ws(c)) {
            char *t = p->scratch + p->stack_top;
            int is_xml = p->tok_len == 3 &&
                (t[0] == 'x' || t[0] == 'X') &&
                (t[1] == 'm' || t[1] == 'M') &&
                (t[2] == 'l' || t[2] == 'L');
            if (is_xml && (p->saw_root || p->depth || p->has_prolog ||
                           t[0] != 'x' || t[1] != 'm' || t[2] != 'l'))
                return fail(p, CIEL_XML_ERR_SYNTAX);
            p->has_prolog = 1;
            p->tok_len = 0;
            p->state = c == '?' ? ST_PI_Q : ST_PI_BODY;
            return CIEL_XML_OK;
        }
        return fail(p, CIEL_XML_ERR_SYNTAX);

    case ST_PI_BODY:
        if (c == '?')
            p->state = ST_PI_Q;
        return CIEL_XML_OK;

    case ST_PI_Q:
        if (c == '>') {
            p->state = ST_TEXT;
            return CIEL_XML_OK;
        }
        p->state = c == '?' ? ST_PI_Q : ST_PI_BODY;
        return CIEL_XML_OK;

    case ST_ENTITY:
        if (c == ';')
            return resolve_entity(p);
        if ((size_t)p->ent_len + 1 >= sizeof(p->ent))
            return fail(p, CIEL_XML_ERR_SYNTAX);
        p->ent[p->ent_len++] = (char)c;
        return CIEL_XML_OK;
    }
    return fail(p, CIEL_XML_ERR_STATE);
}

void ciel_xml_parser_init(ciel_xml_parser_t *p, ciel_xml_handler_t handler,
                          char *scratch, size_t scratch_cap)
{
    if (!p)
        return;
    *p = (ciel_xml_parser_t){
        .handler = handler,
        .scratch = scratch,
        .cap = scratch_cap,
        .state = ST_TEXT,
    };
    if (!scratch || scratch_cap < 16)
        p->error = CIEL_XML_ERR_STATE;
}

int ciel_xml_feed(ciel_xml_parser_t *p, const char *data, size_t len)
{
    if (!p)
        return CIEL_XML_ERR_STATE;
    if (p->error)
        return p->error;
    if (!data && len)
        return fail(p, CIEL_XML_ERR_SYNTAX);
    const unsigned char *ptr = (const unsigned char *)data;
    if (!p->bom_done) {
        while (p->bom_pos < 3 && len) {
            p->bom_buf[p->bom_pos++] = *ptr++;
            len--;
        }
        if (p->bom_pos == 3) {
            p->bom_done = 1;
            if (!(p->bom_buf[0] == 0xef && p->bom_buf[1] == 0xbb && p->bom_buf[2] == 0xbf)) {
                for (unsigned i = 0; i < 3; i++) {
                    int rc = step_byte(p, p->bom_buf[i]);
                    if (rc)
                        return rc;
                }
            }
        }
    }
    for (size_t i = 0; i < len; i++) {
        int rc = step_byte(p, ptr[i]);
        if (rc)
            return rc;
    }
    return CIEL_XML_OK;
}

int ciel_xml_finish(ciel_xml_parser_t *p)
{
    if (!p)
        return CIEL_XML_ERR_STATE;
    if (p->error)
        return p->error;
    if (!p->bom_done && p->bom_pos) {
        p->bom_done = 1;
        for (unsigned i = 0; i < p->bom_pos; i++) {
            int rc = step_byte(p, p->bom_buf[i]);
            if (rc)
                return rc;
        }
    }
    if (p->utf8_need || p->state != ST_TEXT || p->depth || !p->saw_root)
        return fail(p, CIEL_XML_ERR_EOF);
    return CIEL_XML_OK;
}

int ciel_xml_parse(const char *data, size_t len, ciel_xml_handler_t handler,
                   char *scratch, size_t scratch_cap)
{
    ciel_xml_parser_t p;
    ciel_xml_parser_init(&p, handler, scratch, scratch_cap);
    int rc = ciel_xml_feed(&p, data, len);
    return rc ? rc : ciel_xml_finish(&p);
}

int ciel_xml_read(ciel_xml_read_fn read, void *io_ctx, size_t max_bytes,
                  ciel_xml_handler_t handler, char *scratch, size_t scratch_cap)
{
    if (!read)
        return CIEL_XML_ERR_IO;
    ciel_xml_parser_t p;
    ciel_xml_parser_init(&p, handler, scratch, scratch_cap);
    if (p.error)
        return p.error;
    char buf[256];
    size_t total = 0;
    for (;;) {
        int got = read(io_ctx, buf, sizeof(buf));
        if (got < 0 || (unsigned)got > sizeof(buf))
            return CIEL_XML_ERR_IO;
        if (!got)
            break;
        if (max_bytes && ((size_t)got > max_bytes || total > max_bytes - (size_t)got))
            return CIEL_XML_ERR_OVERFLOW;
        total += (size_t)got;
        int rc = ciel_xml_feed(&p, buf, (size_t)got);
        if (rc)
            return rc;
    }
    return ciel_xml_finish(&p);
}
