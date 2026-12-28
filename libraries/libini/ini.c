#include <ini.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { SECTION_MAX = 128 };

typedef struct {
    ciel_ini_handler_t handler;
    unsigned flags, line;
    char *buf;
    size_t cap, used;
    char section[SECTION_MAX];
} parser_t;

static int is_space(char c)
{
    return c == ' ' || c == '\t';
}

static char *trim(char *s, char *end)
{
    while (s < end && is_space(*s))
        s++;
    while (end > s && is_space(end[-1]))
        end--;
    *end = 0;
    return s;
}

static int parse_line(parser_t *p)
{
    p->line++;
    char *s = p->buf;
    char *end = s + p->used;
    if (end > s && end[-1] == '\r')
        end--;
    *end = 0;
    if (!(p->flags & CIEL_INI_STRICT))
        while (s < end && is_space(*s))
            s++;
    if (s == end || *s == '#' || *s == ';')
        return CIEL_INI_OK;
    if (*s == '[') {
        if (!(p->flags & CIEL_INI_STRICT))
            while (end > s && is_space(end[-1]))
                end--;
        if (end <= s + 2 || end[-1] != ']')
            return CIEL_INI_ERR_SYNTAX;
        char *name = s + 1;
        char *name_end = end - 1;
        if (!(p->flags & CIEL_INI_STRICT))
            name = trim(name, name_end);
        else
            *name_end = 0;
        if (!*name)
            return CIEL_INI_ERR_SYNTAX;
        for (const char *c = name; *c; c++)
            if (*c == '[' || *c == ']')
                return CIEL_INI_ERR_SYNTAX;
        size_t n = strlen(name);
        if (n >= sizeof(p->section))
            return CIEL_INI_ERR_OVERFLOW;
        memcpy(p->section, name, n + 1);
        if (p->handler.section && p->handler.section(p->handler.ctx, p->section, p->line))
            return CIEL_INI_ERR_ABORT;
        return CIEL_INI_OK;
    }
    char *eq = memchr(s, '=', (size_t)(end - s));
    if (!eq)
        return CIEL_INI_ERR_SYNTAX;
    char *key = s;
    char *val = eq + 1;
    if (p->flags & CIEL_INI_STRICT) {
        *eq = 0;
        if (!*key || is_space(*key) || is_space(eq[-1]))
            return CIEL_INI_ERR_SYNTAX;
    } else {
        key = trim(key, eq);
        val = trim(val, end);
        if (!*key)
            return CIEL_INI_ERR_SYNTAX;
    }
    if (p->handler.entry && p->handler.entry(p->handler.ctx, p->section, key, val, p->line))
        return CIEL_INI_ERR_ABORT;
    return CIEL_INI_OK;
}

static int feed_bytes(parser_t *p, const char *data, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        char c = data[i];
        if (!c)
            return CIEL_INI_ERR_SYNTAX;
        if (c == '\n') {
            int rc = parse_line(p);
            p->used = 0;
            if (rc)
                return rc;
            continue;
        }
        if (p->used + 1 >= p->cap)
            return CIEL_INI_ERR_OVERFLOW;
        p->buf[p->used++] = c;
    }
    return CIEL_INI_OK;
}

int ciel_ini_read(ciel_ini_read_fn read, void *io_ctx, size_t max_bytes,
                  unsigned flags, ciel_ini_handler_t handler,
                  char *scratch, size_t scratch_cap)
{
    if (!read || !scratch || scratch_cap < 4)
        return CIEL_INI_ERR_SYNTAX;
    parser_t p = {
        .handler = handler,
        .flags = flags,
        .buf = scratch,
        .cap = scratch_cap,
    };
    char chunk[256];
    size_t total = 0;
    unsigned bom = 0;
    int bom_done = 0;
    uint8_t bom_buf[3];
    for (;;) {
        unsigned want = sizeof(chunk);
        int got = read(io_ctx, chunk, want);
        if (got < 0 || (unsigned)got > want)
            return CIEL_INI_ERR_IO;
        if (!got)
            break;
        if (max_bytes && ((size_t)got > max_bytes || total > max_bytes - (size_t)got))
            return CIEL_INI_ERR_OVERFLOW;
        total += (size_t)got;
        const char *ptr = chunk;
        size_t n = (size_t)got;
        if (!bom_done) {
            while (bom < 3 && n) {
                bom_buf[bom++] = (uint8_t)*ptr++;
                n--;
            }
            if (bom == 3) {
                bom_done = 1;
                if (!(bom_buf[0] == 0xef && bom_buf[1] == 0xbb && bom_buf[2] == 0xbf)) {
                    int rc = feed_bytes(&p, (const char *)bom_buf, 3);
                    if (rc)
                        return rc;
                }
            }
        }
        if (n) {
            int rc = feed_bytes(&p, ptr, n);
            if (rc)
                return rc;
        }
    }
    if (!bom_done && bom) {
        int rc = feed_bytes(&p, (const char *)bom_buf, bom);
        if (rc)
            return rc;
    }
    if (p.used)
        return parse_line(&p);
    return CIEL_INI_OK;
}

typedef struct {
    const char *data;
    size_t len, pos;
} mem_reader_t;

static int read_mem(void *ctx, void *dst, unsigned count)
{
    mem_reader_t *m = ctx;
    size_t left = m->len - m->pos;
    if (!left)
        return 0;
    if (count > left)
        count = (unsigned)left;
    memcpy(dst, m->data + m->pos, count);
    m->pos += count;
    return (int)count;
}

int ciel_ini_parse(const char *data, size_t length, unsigned flags,
                   ciel_ini_handler_t handler, char *scratch, size_t scratch_cap)
{
    if (!data && length)
        return CIEL_INI_ERR_SYNTAX;
    mem_reader_t m = {.data = data ? data : "", .len = length};
    return ciel_ini_read(read_mem, &m, 0, flags, handler, scratch, scratch_cap);
}

typedef struct {
    int fd;
    size_t off, end;
} fd_reader_t;

static int read_fd(void *ctx, void *dst, unsigned count)
{
    fd_reader_t *f = ctx;
    if (f->off >= f->end)
        return 0;
    size_t left = f->end - f->off;
    if (count > left)
        count = (unsigned)left;
    ssize_t got = pread(f->fd, dst, count, (off_t)f->off);
    if (got < 0)
        return -1;
    f->off += (size_t)got;
    return (int)got;
}

int ciel_ini_read_fd(int fd, size_t max_bytes, unsigned flags,
                     ciel_ini_handler_t handler)
{
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 0)
        return CIEL_INI_ERR_IO;
    if (max_bytes && (size_t)st.st_size > max_bytes)
        return CIEL_INI_ERR_OVERFLOW;
    char line[512];
    fd_reader_t reader = {.fd = fd, .end = (size_t)st.st_size};
    return ciel_ini_read(read_fd, &reader, max_bytes, flags, handler, line, sizeof(line));
}

void ciel_ini_writer_init(ciel_ini_writer_t *w, ciel_ini_write_fn write, void *ctx)
{
    if (!w)
        return;
    *w = (ciel_ini_writer_t){.write = write, .ctx = ctx};
}

int ciel_ini_writer_flush(ciel_ini_writer_t *w)
{
    if (!w || !w->write)
        return CIEL_INI_ERR_IO;
    if (w->error)
        return w->error;
    if (w->used) {
        if (w->write(w->ctx, w->buf, w->used)) {
            w->error = CIEL_INI_ERR_IO;
            return w->error;
        }
        w->used = 0;
    }
    return CIEL_INI_OK;
}

static int emit(ciel_ini_writer_t *w, const char *s, size_t n)
{
    if (!w || !w->write)
        return CIEL_INI_ERR_IO;
    if (w->error)
        return w->error;
    while (n) {
        unsigned space = sizeof(w->buf) - w->used;
        if (!space) {
            if (ciel_ini_writer_flush(w))
                return w->error;
            space = sizeof(w->buf);
        }
        unsigned take = n < space ? (unsigned)n : space;
        memcpy(w->buf + w->used, s, take);
        w->used += take;
        s += take;
        n -= take;
    }
    return CIEL_INI_OK;
}

static int has_line_break(const char *s)
{
    for (; *s; s++)
        if (*s == '\r' || *s == '\n')
            return 1;
    return 0;
}

int ciel_ini_write_section(ciel_ini_writer_t *w, const char *section)
{
    if (!w || !section || !*section)
        return CIEL_INI_ERR_SYNTAX;
    for (const char *p = section; *p; p++)
        if (*p == '\r' || *p == '\n' || *p == '[' || *p == ']')
            return CIEL_INI_ERR_SYNTAX;
    if (emit(w, "[", 1) || emit(w, section, strlen(section)) || emit(w, "]\n", 2))
        return w->error;
    return CIEL_INI_OK;
}

int ciel_ini_write_pair(ciel_ini_writer_t *w, const char *key, const char *value)
{
    if (!w || !key || !*key || !value || *key == '#' || *key == ';' || *key == '[')
        return CIEL_INI_ERR_SYNTAX;
    for (const char *p = key; *p; p++)
        if (*p == '\r' || *p == '\n' || *p == '=')
            return CIEL_INI_ERR_SYNTAX;
    if (has_line_break(value))
        return CIEL_INI_ERR_SYNTAX;
    if (emit(w, key, strlen(key)) || emit(w, "=", 1) ||
        emit(w, value, strlen(value)) || emit(w, "\n", 1))
        return w->error;
    return CIEL_INI_OK;
}

int ciel_ini_write_int(ciel_ini_writer_t *w, const char *key, int64_t value)
{
    char digits[24];
    unsigned pos = sizeof(digits);
    digits[--pos] = 0;
    uint64_t mag = value < 0 ? (uint64_t)(-(value + 1)) + 1 : (uint64_t)value;
    do {
        digits[--pos] = (char)('0' + mag % 10);
        mag /= 10;
    } while (mag);
    if (value < 0)
        digits[--pos] = '-';
    return ciel_ini_write_pair(w, key, digits + pos);
}

int ciel_ini_write_bool(ciel_ini_writer_t *w, const char *key, int value)
{
    return ciel_ini_write_pair(w, key, value ? "true" : "false");
}

int ciel_ini_write_comment(ciel_ini_writer_t *w, const char *text)
{
    if (!w || !text || has_line_break(text))
        return CIEL_INI_ERR_SYNTAX;
    if (emit(w, "# ", 2) || emit(w, text, strlen(text)) || emit(w, "\n", 1))
        return w->error;
    return CIEL_INI_OK;
}
