#include <json.h>
#include <stdlib.h>
#include <string.h>

enum {
    ST_VALUE, ST_ARR_FIRST, ST_OBJ_FIRST, ST_OBJ_KEY, ST_OBJ_COLON,
    ST_AFTER, ST_STRING, ST_NUMBER, ST_LITERAL,
};
enum {
    STR_PLAIN, STR_ESC, STR_U0, STR_U1, STR_U2, STR_U3,
    STR_SURR_BS, STR_SURR_U, STR_SURR_0, STR_SURR_1, STR_SURR_2, STR_SURR_3,
};
enum {
    NUM_SIGN, NUM_ZERO, NUM_INT, NUM_DOT, NUM_FRAC,
    NUM_EXP_SIGN, NUM_EXP_FIRST, NUM_EXP,
};
enum { LIT_TRUE, LIT_FALSE, LIT_NULL };

static const char *const LITERALS[] = {"true", "false", "null"};

static int is_ws(unsigned char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static int hex_digit(unsigned char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

static int stack_is_obj(const uint8_t *stack, uint8_t depth)
{
    unsigned idx = depth - 1u;
    return (stack[idx >> 3] >> (idx & 7u)) & 1u;
}

static int stack_push(uint8_t *stack, uint8_t *depth, int obj)
{
    if (*depth >= CIEL_JSON_MAX_DEPTH)
        return CIEL_JSON_ERR_DEPTH;
    unsigned idx = (*depth)++;
    if (obj)
        stack[idx >> 3] |= (uint8_t)(1u << (idx & 7u));
    else
        stack[idx >> 3] &= (uint8_t)~(1u << (idx & 7u));
    return CIEL_JSON_OK;
}

static int fail(ciel_json_parser_t *p, int err)
{
    p->error = err;
    return err;
}

static int scratch_push(ciel_json_parser_t *p, char c)
{
    if (p->used + 1 >= p->cap)
        return fail(p, CIEL_JSON_ERR_OVERFLOW);
    p->scratch[p->used++] = c;
    return CIEL_JSON_OK;
}

static int scratch_utf8(ciel_json_parser_t *p, uint32_t cp)
{
    if (cp <= 0x7fu)
        return scratch_push(p, (char)cp);
    if (cp <= 0x7ffu) {
        if (scratch_push(p, (char)(0xc0u | (cp >> 6))) ||
            scratch_push(p, (char)(0x80u | (cp & 0x3fu))))
            return p->error;
        return CIEL_JSON_OK;
    }
    if (cp <= 0xffffu) {
        if (scratch_push(p, (char)(0xe0u | (cp >> 12))) ||
            scratch_push(p, (char)(0x80u | ((cp >> 6) & 0x3fu))) ||
            scratch_push(p, (char)(0x80u | (cp & 0x3fu))))
            return p->error;
        return CIEL_JSON_OK;
    }
    if (scratch_push(p, (char)(0xf0u | (cp >> 18))) ||
        scratch_push(p, (char)(0x80u | ((cp >> 12) & 0x3fu))) ||
        scratch_push(p, (char)(0x80u | ((cp >> 6) & 0x3fu))) ||
        scratch_push(p, (char)(0x80u | (cp & 0x3fu))))
        return p->error;
    return CIEL_JSON_OK;
}

void ciel_json_parser_init(ciel_json_parser_t *p, ciel_json_handler_t handler,
                           char *scratch, size_t scratch_cap)
{
    if (!p)
        return;
    *p = (ciel_json_parser_t){
        .handler = handler,
        .scratch = scratch,
        .cap = scratch_cap,
        .state = ST_VALUE,
    };
    if (!scratch || scratch_cap < 2)
        p->error = CIEL_JSON_ERR_STATE;
}

static int emit_number(ciel_json_parser_t *p)
{
    p->scratch[p->used] = 0;
    p->state = ST_AFTER;
    if (p->handler.number &&
        p->handler.number(p->handler.ctx, p->scratch, p->used))
        return fail(p, CIEL_JSON_ERR_ABORT);
    return CIEL_JSON_OK;
}

static int step_string(ciel_json_parser_t *p, unsigned char c)
{
    if (p->sub == STR_PLAIN) {
        if (p->utf8_need) {
            if ((c & 0xc0u) != 0x80u)
                return fail(p, CIEL_JSON_ERR_SYNTAX);
            p->utf8_cp = (p->utf8_cp << 6) | (c & 0x3fu);
            if (scratch_push(p, (char)c))
                return p->error;
            if (--p->utf8_need == 0) {
                if (p->utf8_cp < p->utf8_min || p->utf8_cp > 0x10ffffu ||
                    (p->utf8_cp >= 0xd800u && p->utf8_cp <= 0xdfffu))
                    return fail(p, CIEL_JSON_ERR_SYNTAX);
            }
            return CIEL_JSON_OK;
        }
        if (c == '"') {
            p->scratch[p->used] = 0;
            if (p->is_key) {
                p->state = ST_OBJ_COLON;
                if (p->handler.key &&
                    p->handler.key(p->handler.ctx, p->scratch, p->used))
                    return fail(p, CIEL_JSON_ERR_ABORT);
            } else {
                p->state = ST_AFTER;
                if (p->handler.string &&
                    p->handler.string(p->handler.ctx, p->scratch, p->used))
                    return fail(p, CIEL_JSON_ERR_ABORT);
            }
            return CIEL_JSON_OK;
        }
        if (c == '\\') {
            p->sub = STR_ESC;
            return CIEL_JSON_OK;
        }
        if (c < 0x20u)
            return fail(p, CIEL_JSON_ERR_SYNTAX);
        if (c >= 0x80u) {
            if ((c & 0xe0u) == 0xc0u) {
                p->utf8_need = 1;
                p->utf8_cp = c & 0x1fu;
                p->utf8_min = 0x80u;
            } else if ((c & 0xf0u) == 0xe0u) {
                p->utf8_need = 2;
                p->utf8_cp = c & 0x0fu;
                p->utf8_min = 0x800u;
            } else if ((c & 0xf8u) == 0xf0u) {
                p->utf8_need = 3;
                p->utf8_cp = c & 0x07u;
                p->utf8_min = 0x10000u;
            } else {
                return fail(p, CIEL_JSON_ERR_SYNTAX);
            }
        }
        return scratch_push(p, (char)c);
    }
    if (p->sub == STR_ESC) {
        char out;
        switch (c) {
        case '"': case '\\': case '/': out = (char)c; break;
        case 'b': out = '\b'; break;
        case 'f': out = '\f'; break;
        case 'n': out = '\n'; break;
        case 'r': out = '\r'; break;
        case 't': out = '\t'; break;
        case 'u':
            p->u_val = 0;
            p->sub = STR_U0;
            return CIEL_JSON_OK;
        default:
            return fail(p, CIEL_JSON_ERR_SYNTAX);
        }
        p->sub = STR_PLAIN;
        return scratch_push(p, out);
    }
    if (p->sub >= STR_U0 && p->sub <= STR_U3) {
        int d = hex_digit(c);
        if (d < 0)
            return fail(p, CIEL_JSON_ERR_SYNTAX);
        p->u_val = (uint16_t)((p->u_val << 4) | (unsigned)d);
        if (p->sub < STR_U3) {
            p->sub++;
            return CIEL_JSON_OK;
        }
        if (p->u_val >= 0xd800u && p->u_val <= 0xdbffu) {
            p->hi_surr = p->u_val;
            p->sub = STR_SURR_BS;
            return CIEL_JSON_OK;
        }
        if (p->u_val >= 0xdc00u && p->u_val <= 0xdfffu)
            return fail(p, CIEL_JSON_ERR_SYNTAX);
        p->sub = STR_PLAIN;
        return scratch_utf8(p, p->u_val);
    }
    if (p->sub == STR_SURR_BS) {
        if (c != '\\')
            return fail(p, CIEL_JSON_ERR_SYNTAX);
        p->sub = STR_SURR_U;
        return CIEL_JSON_OK;
    }
    if (p->sub == STR_SURR_U) {
        if (c != 'u')
            return fail(p, CIEL_JSON_ERR_SYNTAX);
        p->u_val = 0;
        p->sub = STR_SURR_0;
        return CIEL_JSON_OK;
    }
    int d = hex_digit(c);
    if (d < 0)
        return fail(p, CIEL_JSON_ERR_SYNTAX);
    p->u_val = (uint16_t)((p->u_val << 4) | (unsigned)d);
    if (p->sub < STR_SURR_3) {
        p->sub++;
        return CIEL_JSON_OK;
    }
    if (p->u_val < 0xdc00u || p->u_val > 0xdfffu)
        return fail(p, CIEL_JSON_ERR_SYNTAX);
    uint32_t cp = 0x10000u + (((uint32_t)(p->hi_surr - 0xd800u) << 10) |
                              (uint32_t)(p->u_val - 0xdc00u));
    p->sub = STR_PLAIN;
    return scratch_utf8(p, cp);
}

static int step_byte(ciel_json_parser_t *p, unsigned char c)
{
again:
    if (p->state == ST_STRING)
        return step_string(p, c);
    if (p->state == ST_LITERAL) {
        const char *lit = LITERALS[p->lit_kind];
        if ((char)c != lit[p->lit_pos])
            return fail(p, CIEL_JSON_ERR_SYNTAX);
        p->lit_pos++;
        if (!lit[p->lit_pos]) {
            p->state = ST_AFTER;
            if (p->lit_kind == LIT_NULL) {
                if (p->handler.null_val && p->handler.null_val(p->handler.ctx))
                    return fail(p, CIEL_JSON_ERR_ABORT);
            } else {
                if (p->handler.bool_val &&
                    p->handler.bool_val(p->handler.ctx, p->lit_kind == LIT_TRUE))
                    return fail(p, CIEL_JSON_ERR_ABORT);
            }
        }
        return CIEL_JSON_OK;
    }
    if (p->state == ST_NUMBER) {
        int accept = 0;
        switch (p->sub) {
        case NUM_SIGN:
            if (c == '0') { p->sub = NUM_ZERO; accept = 1; }
            else if (c >= '1' && c <= '9') { p->sub = NUM_INT; accept = 1; }
            else return fail(p, CIEL_JSON_ERR_SYNTAX);
            break;
        case NUM_ZERO:
            if (c == '.') { p->sub = NUM_DOT; accept = 1; }
            else if (c == 'e' || c == 'E') { p->sub = NUM_EXP_SIGN; accept = 1; }
            break;
        case NUM_INT:
            if (c >= '0' && c <= '9') accept = 1;
            else if (c == '.') { p->sub = NUM_DOT; accept = 1; }
            else if (c == 'e' || c == 'E') { p->sub = NUM_EXP_SIGN; accept = 1; }
            break;
        case NUM_DOT:
            if (c >= '0' && c <= '9') { p->sub = NUM_FRAC; accept = 1; }
            else return fail(p, CIEL_JSON_ERR_SYNTAX);
            break;
        case NUM_FRAC:
            if (c >= '0' && c <= '9') accept = 1;
            else if (c == 'e' || c == 'E') { p->sub = NUM_EXP_SIGN; accept = 1; }
            break;
        case NUM_EXP_SIGN:
            if (c == '+' || c == '-') { p->sub = NUM_EXP_FIRST; accept = 1; }
            else if (c >= '0' && c <= '9') { p->sub = NUM_EXP; accept = 1; }
            else return fail(p, CIEL_JSON_ERR_SYNTAX);
            break;
        case NUM_EXP_FIRST:
            if (c >= '0' && c <= '9') { p->sub = NUM_EXP; accept = 1; }
            else return fail(p, CIEL_JSON_ERR_SYNTAX);
            break;
        case NUM_EXP:
            if (c >= '0' && c <= '9') accept = 1;
            break;
        }
        if (accept)
            return scratch_push(p, (char)c);
        if (emit_number(p))
            return p->error;
        goto again;
    }

    if (is_ws(c))
        return CIEL_JSON_OK;

    if (p->state == ST_ARR_FIRST) {
        if (c == ']') {
            p->depth--;
            p->state = ST_AFTER;
            if (p->handler.end_array && p->handler.end_array(p->handler.ctx))
                return fail(p, CIEL_JSON_ERR_ABORT);
            return CIEL_JSON_OK;
        }
        p->state = ST_VALUE;
    }

    if (p->state == ST_OBJ_FIRST) {
        if (c == '}') {
            p->depth--;
            p->state = ST_AFTER;
            if (p->handler.end_object && p->handler.end_object(p->handler.ctx))
                return fail(p, CIEL_JSON_ERR_ABORT);
            return CIEL_JSON_OK;
        }
        p->state = ST_OBJ_KEY;
    }

    if (p->state == ST_OBJ_KEY) {
        if (c != '"')
            return fail(p, CIEL_JSON_ERR_SYNTAX);
        p->state = ST_STRING;
        p->sub = STR_PLAIN;
        p->is_key = 1;
        p->used = 0;
        p->utf8_need = 0;
        return CIEL_JSON_OK;
    }

    if (p->state == ST_OBJ_COLON) {
        if (c != ':')
            return fail(p, CIEL_JSON_ERR_SYNTAX);
        p->state = ST_VALUE;
        return CIEL_JSON_OK;
    }

    if (p->state == ST_AFTER) {
        if (!p->depth)
            return fail(p, CIEL_JSON_ERR_SYNTAX);
        int obj = stack_is_obj(p->stack, p->depth);
        if (c == ',') {
            p->state = obj ? ST_OBJ_KEY : ST_VALUE;
            return CIEL_JSON_OK;
        }
        if (obj && c == '}') {
            p->depth--;
            if (p->handler.end_object && p->handler.end_object(p->handler.ctx))
                return fail(p, CIEL_JSON_ERR_ABORT);
            return CIEL_JSON_OK;
        }
        if (!obj && c == ']') {
            p->depth--;
            if (p->handler.end_array && p->handler.end_array(p->handler.ctx))
                return fail(p, CIEL_JSON_ERR_ABORT);
            return CIEL_JSON_OK;
        }
        return fail(p, CIEL_JSON_ERR_SYNTAX);
    }

    /* ST_VALUE */
    switch (c) {
    case '{': {
        int rc = stack_push(p->stack, &p->depth, 1);
        if (rc)
            return fail(p, rc);
        p->state = ST_OBJ_FIRST;
        if (p->handler.begin_object && p->handler.begin_object(p->handler.ctx))
            return fail(p, CIEL_JSON_ERR_ABORT);
        return CIEL_JSON_OK;
    }
    case '[': {
        int rc = stack_push(p->stack, &p->depth, 0);
        if (rc)
            return fail(p, rc);
        p->state = ST_ARR_FIRST;
        if (p->handler.begin_array && p->handler.begin_array(p->handler.ctx))
            return fail(p, CIEL_JSON_ERR_ABORT);
        return CIEL_JSON_OK;
    }
    case '"':
        p->state = ST_STRING;
        p->sub = STR_PLAIN;
        p->is_key = 0;
        p->used = 0;
        p->utf8_need = 0;
        return CIEL_JSON_OK;
    case 't':
        p->state = ST_LITERAL;
        p->lit_kind = LIT_TRUE;
        p->lit_pos = 1;
        return CIEL_JSON_OK;
    case 'f':
        p->state = ST_LITERAL;
        p->lit_kind = LIT_FALSE;
        p->lit_pos = 1;
        return CIEL_JSON_OK;
    case 'n':
        p->state = ST_LITERAL;
        p->lit_kind = LIT_NULL;
        p->lit_pos = 1;
        return CIEL_JSON_OK;
    case '-':
        p->state = ST_NUMBER;
        p->sub = NUM_SIGN;
        p->used = 0;
        return scratch_push(p, '-');
    case '0':
        p->state = ST_NUMBER;
        p->sub = NUM_ZERO;
        p->used = 0;
        return scratch_push(p, '0');
    default:
        if (c >= '1' && c <= '9') {
            p->state = ST_NUMBER;
            p->sub = NUM_INT;
            p->used = 0;
            return scratch_push(p, (char)c);
        }
        return fail(p, CIEL_JSON_ERR_SYNTAX);
    }
}

int ciel_json_feed(ciel_json_parser_t *p, const char *data, size_t len)
{
    if (!p)
        return CIEL_JSON_ERR_STATE;
    if (p->error)
        return p->error;
    if (!data && len)
        return fail(p, CIEL_JSON_ERR_SYNTAX);
    for (size_t i = 0; i < len; i++) {
        int rc = step_byte(p, (unsigned char)data[i]);
        if (rc)
            return rc;
    }
    return CIEL_JSON_OK;
}

int ciel_json_finish(ciel_json_parser_t *p)
{
    if (!p)
        return CIEL_JSON_ERR_STATE;
    if (p->error)
        return p->error;
    if (p->state == ST_NUMBER) {
        if (p->sub != NUM_ZERO && p->sub != NUM_INT &&
            p->sub != NUM_FRAC && p->sub != NUM_EXP)
            return fail(p, CIEL_JSON_ERR_EOF);
        if (emit_number(p))
            return p->error;
    }
    if (p->state != ST_AFTER || p->depth)
        return fail(p, CIEL_JSON_ERR_EOF);
    return CIEL_JSON_OK;
}

int ciel_json_parse(const char *data, size_t len, ciel_json_handler_t handler,
                    char *scratch, size_t scratch_cap)
{
    ciel_json_parser_t p;
    ciel_json_parser_init(&p, handler, scratch, scratch_cap);
    int rc = ciel_json_feed(&p, data, len);
    return rc ? rc : ciel_json_finish(&p);
}

int ciel_json_read(ciel_json_read_fn read, void *io_ctx, size_t max_bytes,
                   ciel_json_handler_t handler, char *scratch, size_t scratch_cap)
{
    if (!read)
        return CIEL_JSON_ERR_IO;
    ciel_json_parser_t p;
    ciel_json_parser_init(&p, handler, scratch, scratch_cap);
    if (p.error)
        return p.error;
    char buf[256];
    size_t total = 0;
    for (;;) {
        int got = read(io_ctx, buf, sizeof(buf));
        if (got < 0 || (unsigned)got > sizeof(buf))
            return CIEL_JSON_ERR_IO;
        if (!got)
            break;
        if (max_bytes && ((size_t)got > max_bytes || total > max_bytes - (size_t)got))
            return CIEL_JSON_ERR_OVERFLOW;
        total += (size_t)got;
        int rc = ciel_json_feed(&p, buf, (size_t)got);
        if (rc)
            return rc;
    }
    return ciel_json_finish(&p);
}

int ciel_json_parse_int(const char *text, size_t len, int64_t *out)
{
    if (!text || !len || !out)
        return CIEL_JSON_ERR_SYNTAX;
    size_t i = 0;
    int neg = 0;
    if (text[i] == '-') {
        neg = 1;
        i++;
        if (i >= len)
            return CIEL_JSON_ERR_SYNTAX;
    }
    if (text[i] == '0' && i + 1 < len)
        return CIEL_JSON_ERR_SYNTAX;
    uint64_t acc = 0;
    uint64_t limit = neg ? (uint64_t)INT64_MAX + 1u : (uint64_t)INT64_MAX;
    for (; i < len; i++) {
        if (text[i] < '0' || text[i] > '9')
            return CIEL_JSON_ERR_SYNTAX;
        unsigned d = (unsigned)(text[i] - '0');
        if (acc > (limit - d) / 10u)
            return CIEL_JSON_ERR_OVERFLOW;
        acc = acc * 10u + d;
    }
    *out = neg ? (acc == (uint64_t)INT64_MAX + 1u ? INT64_MIN : -(int64_t)acc) : (int64_t)acc;
    return CIEL_JSON_OK;
}

int ciel_json_parse_double(const char *text, size_t len, double *out)
{
    if (!text || !len || !out || len >= 128)
        return CIEL_JSON_ERR_SYNTAX;
    char copy[128];
    memcpy(copy, text, len);
    copy[len] = 0;
    char *end = NULL;
    double v = strtod(copy, &end);
    if (!end || (size_t)(end - copy) != len)
        return CIEL_JSON_ERR_SYNTAX;
    *out = v;
    return CIEL_JSON_OK;
}

/* Streaming RFC 8259 writer */
enum {
    W_ROOT, W_DONE, W_ARR_FIRST, W_ARR_NEXT,
    W_OBJ_FIRST, W_OBJ_KEY, W_OBJ_VAL,
};

void ciel_json_writer_init(ciel_json_writer_t *w, ciel_json_write_fn write, void *ctx)
{
    if (!w)
        return;
    *w = (ciel_json_writer_t){.write = write, .ctx = ctx, .expect = W_ROOT};
}

int ciel_json_writer_flush(ciel_json_writer_t *w)
{
    if (!w || !w->write)
        return CIEL_JSON_ERR_IO;
    if (w->error)
        return w->error;
    if (w->used) {
        if (w->write(w->ctx, w->buf, w->used)) {
            w->error = CIEL_JSON_ERR_IO;
            return w->error;
        }
        w->used = 0;
    }
    return CIEL_JSON_OK;
}

static int w_emit(ciel_json_writer_t *w, const char *s, size_t n)
{
    if (!w || !w->write)
        return CIEL_JSON_ERR_IO;
    if (w->error)
        return w->error;
    while (n) {
        unsigned space = sizeof(w->buf) - w->used;
        if (!space) {
            if (ciel_json_writer_flush(w))
                return w->error;
            space = sizeof(w->buf);
        }
        unsigned take = n < space ? (unsigned)n : space;
        memcpy(w->buf + w->used, s, take);
        w->used += take;
        s += take;
        n -= take;
    }
    return CIEL_JSON_OK;
}

static int w_before_value(ciel_json_writer_t *w)
{
    if (!w)
        return CIEL_JSON_ERR_STATE;
    if (w->error)
        return w->error;
    if (w->expect == W_ROOT || w->expect == W_ARR_FIRST || w->expect == W_OBJ_VAL)
        return CIEL_JSON_OK;
    if (w->expect == W_ARR_NEXT)
        return w_emit(w, ",", 1);
    w->error = CIEL_JSON_ERR_STATE;
    return w->error;
}

static void w_after_value(ciel_json_writer_t *w)
{
    if (!w->depth)
        w->expect = W_DONE;
    else
        w->expect = stack_is_obj(w->stack, w->depth) ? W_OBJ_KEY : W_ARR_NEXT;
}

static int w_emit_escaped(ciel_json_writer_t *w, const char *text, size_t len)
{
    static const char HEX[] = "0123456789abcdef";
    if (!text && len) {
        w->error = CIEL_JSON_ERR_SYNTAX;
        return w->error;
    }
    /* Validate UTF-8 before emitting. */
    for (size_t i = 0; i < len;) {
        unsigned char c = (unsigned char)text[i];
        if (c < 0x80u) {
            i++;
            continue;
        }
        size_t need;
        uint32_t cp, min;
        if ((c & 0xe0u) == 0xc0u) { need = 1; cp = c & 0x1fu; min = 0x80u; }
        else if ((c & 0xf0u) == 0xe0u) { need = 2; cp = c & 0x0fu; min = 0x800u; }
        else if ((c & 0xf8u) == 0xf0u) { need = 3; cp = c & 0x07u; min = 0x10000u; }
        else { w->error = CIEL_JSON_ERR_SYNTAX; return w->error; }
        if (i + need >= len) { w->error = CIEL_JSON_ERR_SYNTAX; return w->error; }
        for (size_t k = 1; k <= need; k++) {
            unsigned char b = (unsigned char)text[i + k];
            if ((b & 0xc0u) != 0x80u) { w->error = CIEL_JSON_ERR_SYNTAX; return w->error; }
            cp = (cp << 6) | (b & 0x3fu);
        }
        if (cp < min || cp > 0x10ffffu || (cp >= 0xd800u && cp <= 0xdfffu)) {
            w->error = CIEL_JSON_ERR_SYNTAX;
            return w->error;
        }
        i += need + 1;
    }
    if (w_emit(w, "\"", 1))
        return w->error;
    size_t run = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)text[i];
        const char *esc = NULL;
        char ubuf[6];
        size_t elen = 2;
        switch (c) {
        case '"': esc = "\\\""; break;
        case '\\': esc = "\\\\"; break;
        case '\b': esc = "\\b"; break;
        case '\f': esc = "\\f"; break;
        case '\n': esc = "\\n"; break;
        case '\r': esc = "\\r"; break;
        case '\t': esc = "\\t"; break;
        default:
            if (c < 0x20u) {
                ubuf[0] = '\\'; ubuf[1] = 'u'; ubuf[2] = '0'; ubuf[3] = '0';
                ubuf[4] = HEX[c >> 4]; ubuf[5] = HEX[c & 15u];
                esc = ubuf;
                elen = 6;
            }
            break;
        }
        if (esc) {
            if (i > run && w_emit(w, text + run, i - run))
                return w->error;
            if (w_emit(w, esc, elen))
                return w->error;
            run = i + 1;
        }
    }
    if (len > run && w_emit(w, text + run, len - run))
        return w->error;
    return w_emit(w, "\"", 1);
}

int ciel_json_begin_object(ciel_json_writer_t *w)
{
    if (w_before_value(w))
        return w->error;
    int rc = stack_push(w->stack, &w->depth, 1);
    if (rc) {
        w->error = rc;
        return rc;
    }
    if (w_emit(w, "{", 1))
        return w->error;
    w->expect = W_OBJ_FIRST;
    return CIEL_JSON_OK;
}

int ciel_json_end_object(ciel_json_writer_t *w)
{
    if (!w)
        return CIEL_JSON_ERR_STATE;
    if (w->error)
        return w->error;
    if (!w->depth || !stack_is_obj(w->stack, w->depth) ||
        (w->expect != W_OBJ_FIRST && w->expect != W_OBJ_KEY)) {
        w->error = CIEL_JSON_ERR_STATE;
        return w->error;
    }
    w->depth--;
    if (w_emit(w, "}", 1))
        return w->error;
    w_after_value(w);
    return CIEL_JSON_OK;
}

int ciel_json_begin_array(ciel_json_writer_t *w)
{
    if (w_before_value(w))
        return w->error;
    int rc = stack_push(w->stack, &w->depth, 0);
    if (rc) {
        w->error = rc;
        return rc;
    }
    if (w_emit(w, "[", 1))
        return w->error;
    w->expect = W_ARR_FIRST;
    return CIEL_JSON_OK;
}

int ciel_json_end_array(ciel_json_writer_t *w)
{
    if (!w)
        return CIEL_JSON_ERR_STATE;
    if (w->error)
        return w->error;
    if (!w->depth || stack_is_obj(w->stack, w->depth) ||
        (w->expect != W_ARR_FIRST && w->expect != W_ARR_NEXT)) {
        w->error = CIEL_JSON_ERR_STATE;
        return w->error;
    }
    w->depth--;
    if (w_emit(w, "]", 1))
        return w->error;
    w_after_value(w);
    return CIEL_JSON_OK;
}

int ciel_json_key_n(ciel_json_writer_t *w, const char *key, size_t len)
{
    if (!w)
        return CIEL_JSON_ERR_STATE;
    if (w->error)
        return w->error;
    if (w->expect != W_OBJ_FIRST && w->expect != W_OBJ_KEY) {
        w->error = CIEL_JSON_ERR_STATE;
        return w->error;
    }
    if (w->expect == W_OBJ_KEY && w_emit(w, ",", 1))
        return w->error;
    if (w_emit_escaped(w, key, len) || w_emit(w, ":", 1))
        return w->error;
    w->expect = W_OBJ_VAL;
    return CIEL_JSON_OK;
}

int ciel_json_key(ciel_json_writer_t *w, const char *key)
{
    if (!key)
        return CIEL_JSON_ERR_SYNTAX;
    return ciel_json_key_n(w, key, strlen(key));
}

int ciel_json_string_n(ciel_json_writer_t *w, const char *text, size_t len)
{
    if (w_before_value(w) || w_emit_escaped(w, text, len))
        return w->error;
    w_after_value(w);
    return CIEL_JSON_OK;
}

int ciel_json_string(ciel_json_writer_t *w, const char *text)
{
    if (!text)
        return CIEL_JSON_ERR_SYNTAX;
    return ciel_json_string_n(w, text, strlen(text));
}

static int w_emit_uint(ciel_json_writer_t *w, uint64_t mag, int neg)
{
    char digits[24];
    unsigned pos = sizeof(digits);
    do {
        digits[--pos] = (char)('0' + mag % 10u);
        mag /= 10u;
    } while (mag);
    if (neg)
        digits[--pos] = '-';
    if (w_before_value(w) || w_emit(w, digits + pos, sizeof(digits) - pos))
        return w->error;
    w_after_value(w);
    return CIEL_JSON_OK;
}

int ciel_json_int(ciel_json_writer_t *w, int64_t value)
{
    uint64_t mag = value < 0 ? (uint64_t)(-(value + 1)) + 1u : (uint64_t)value;
    return w_emit_uint(w, mag, value < 0);
}

int ciel_json_uint(ciel_json_writer_t *w, uint64_t value)
{
    return w_emit_uint(w, value, 0);
}

int ciel_json_bool(ciel_json_writer_t *w, int value)
{
    const char *s = value ? "true" : "false";
    if (w_before_value(w) || w_emit(w, s, value ? 4 : 5))
        return w->error;
    w_after_value(w);
    return CIEL_JSON_OK;
}

int ciel_json_null(ciel_json_writer_t *w)
{
    if (w_before_value(w) || w_emit(w, "null", 4))
        return w->error;
    w_after_value(w);
    return CIEL_JSON_OK;
}

int ciel_json_raw_number(ciel_json_writer_t *w, const char *text, size_t len)
{
    if (!w)
        return CIEL_JSON_ERR_STATE;
    if (w->error)
        return w->error;
    if (!text || !len) {
        w->error = CIEL_JSON_ERR_SYNTAX;
        return w->error;
    }
    size_t i = 0;
    if (text[i] == '-')
        i++;
    if (i >= len) { w->error = CIEL_JSON_ERR_SYNTAX; return w->error; }
    if (text[i] == '0') {
        i++;
    } else if (text[i] >= '1' && text[i] <= '9') {
        while (i < len && text[i] >= '0' && text[i] <= '9')
            i++;
    } else {
        w->error = CIEL_JSON_ERR_SYNTAX;
        return w->error;
    }
    if (i < len && text[i] == '.') {
        i++;
        if (i >= len || text[i] < '0' || text[i] > '9') {
            w->error = CIEL_JSON_ERR_SYNTAX;
            return w->error;
        }
        while (i < len && text[i] >= '0' && text[i] <= '9')
            i++;
    }
    if (i < len && (text[i] == 'e' || text[i] == 'E')) {
        i++;
        if (i < len && (text[i] == '+' || text[i] == '-'))
            i++;
        if (i >= len || text[i] < '0' || text[i] > '9') {
            w->error = CIEL_JSON_ERR_SYNTAX;
            return w->error;
        }
        while (i < len && text[i] >= '0' && text[i] <= '9')
            i++;
    }
    if (i != len) {
        w->error = CIEL_JSON_ERR_SYNTAX;
        return w->error;
    }
    if (w_before_value(w) || w_emit(w, text, len))
        return w->error;
    w_after_value(w);
    return CIEL_JSON_OK;
}

int ciel_json_writer_finish(ciel_json_writer_t *w)
{
    if (!w)
        return CIEL_JSON_ERR_STATE;
    if (w->error)
        return w->error;
    if (w->depth || w->expect != W_DONE) {
        w->error = CIEL_JSON_ERR_STATE;
        return w->error;
    }
    return ciel_json_writer_flush(w);
}
