#include <fcntl.h>
#include <font.h>
#include <ini.h>
#include <json.h>
#include <string.h>
#include <unistd.h>
#include <xml.h>

typedef struct { char buf[256]; size_t used; } buf_t;

static int buf_write(void *ctx, const void *src, unsigned n)
{
    buf_t *b = ctx;
    if (b->used + n >= sizeof(b->buf))
        return -1;
    memcpy(b->buf + b->used, src, n);
    b->used += n;
    b->buf[b->used] = 0;
    return 0;
}

typedef struct { unsigned sections, entries; int ok; } ini_st_t;

static int ini_sec(void *ctx, const char *sec, unsigned line)
{
    ini_st_t *s = ctx;
    (void)line;
    s->sections++;
    return strcmp(sec, "ciel") != 0;
}

static int ini_ent(void *ctx, const char *sec, const char *k, const char *v, unsigned line)
{
    ini_st_t *s = ctx;
    (void)line;
    s->entries++;
    if (!strcmp(sec, "ciel") && !strcmp(k, "ram") && !strcmp(v, "8"))
        s->ok = 1;
    return 0;
}

static int test_ini(void)
{
    buf_t out = {0};
    ini_writer_t w;
    ini_writer_init(&w, buf_write, &out);
    if (ini_write_section(&w, "ciel") ||
        ini_write_int(&w, "ram", 8) ||
        ini_write_bool(&w, "native", 1) ||
        ini_writer_flush(&w))
        return 1;
    int fd = open("/tmp/datalibs.ini", O_RDWR | O_CREAT | O_TRUNC, 0600);
    if (fd < 0)
        return 2;
    int rc = 0;
    if (write(fd, out.buf, out.used) != (ssize_t)out.used || lseek(fd, 3, SEEK_SET) != 3)
        rc = 3;
    ini_st_t st = {0};
    ini_handler_t h = {&st, ini_sec, ini_ent};
    if (!rc && (ini_read_fd(fd, 1024, INI_STRICT, h) != INI_OK ||
                lseek(fd, 0, SEEK_CUR) != 3 || st.sections != 1 || st.entries != 2 || !st.ok))
        rc = 4;
    close(fd);
    unlink("/tmp/datalibs.ini");
    return rc;
}

static int j_null(void *ctx) { return json_null(ctx); }
static int j_bool(void *ctx, int v) { return json_bool(ctx, v); }
static int j_num(void *ctx, const char *s, size_t n) { return json_raw_number(ctx, s, n); }
static int j_str(void *ctx, const char *s, size_t n) { return json_string_n(ctx, s, n); }
static int j_key(void *ctx, const char *s, size_t n) { return json_key_n(ctx, s, n); }
static int j_bo(void *ctx) { return json_begin_object(ctx); }
static int j_eo(void *ctx) { return json_end_object(ctx); }
static int j_ba(void *ctx) { return json_begin_array(ctx); }
static int j_ea(void *ctx) { return json_end_array(ctx); }

static int test_json(void)
{
    const char *src = "{\"os\":\"Ciel\",\"mb\":8,\"ok\":true,\"icon\":\"\\uD83D\\uDE00\"}";
    buf_t out = {0};
    json_writer_t w;
    json_writer_init(&w, buf_write, &out);
    json_handler_t h = {&w, j_null, j_bool, j_num, j_str, j_key, j_bo, j_eo, j_ba, j_ea};
    char scratch[128];
    json_parser_t p;
    json_parser_init(&p, h, scratch, sizeof(scratch));
    for (size_t i = 0; src[i]; i++)
        if (json_feed(&p, src + i, 1))
            return 10;
    if (json_finish(&p) || json_writer_finish(&w))
        return 11;
    if (strcmp(out.buf, "{\"os\":\"Ciel\",\"mb\":8,\"ok\":true,\"icon\":\"\xf0\x9f\x98\x80\"}"))
        return 12;
    int64_t v = 0;
    if (json_parse_int("-8192", 5, &v) || v != -8192)
        return 13;
    return 0;
}

typedef struct { unsigned open, close, attr_ok, text_ok; } xml_st_t;

static int x_start(void *ctx, const char *name)
{
    xml_st_t *s = ctx;
    (void)name;
    s->open++;
    return 0;
}
static int x_attr(void *ctx, const char *name, const char *val, size_t len)
{
    xml_st_t *s = ctx;
    if (!strcmp(name, "k") && len == 3 && !memcmp(val, "a&b", 3))
        s->attr_ok = 1;
    return 0;
}
static int x_end(void *ctx, const char *name)
{
    xml_st_t *s = ctx;
    (void)name;
    s->close++;
    return 0;
}
static int x_text(void *ctx, const char *data, size_t len)
{
    xml_st_t *s = ctx;
    if (len == 4 && !memcmp(data, "Ciel", 4))
        s->text_ok = 1;
    return 0;
}

static int test_xml(void)
{
    const char *doc = "<?xml version=\"1.0\"?><doc k=\"a&amp;b\"><![CDATA[Ciel]]></doc>";
    xml_st_t st = {0};
    xml_handler_t h = {&st, x_start, x_attr, x_end, x_text};
    char scratch[128];
    xml_parser_t p;
    xml_parser_init(&p, h, scratch, sizeof(scratch));
    for (size_t i = 0; doc[i]; i++)
        if (xml_feed(&p, doc + i, 1))
            return 20;
    if (xml_finish(&p) || st.open != 1 || st.close != 1 || !st.attr_ok || !st.text_ok)
        return 21;
    const char *dtd = "<!DOCTYPE x><x/>";
    if (xml_parse(dtd, strlen(dtd), h, scratch, sizeof(scratch)) != XML_ERR_DTD)
        return 22;
    return 0;
}

static int test_font(void)
{
    const font_t *font = font_monospace();
    font_metrics_t m = {0};
    font_metrics(font, &m);
    if (m.width != 8 || m.height != 16)
        return 30;
    if (font_measure(font, "Ciel", 4) != 32)
        return 31;
    static uint32_t pixels[32 * 16];
    memset(pixels, 0, sizeof(pixels));
    font_surface_t surf = {pixels, 32, 0, 0, 32, 16, 32};
    unsigned drawn = font_draw(font, &surf, 0, 0, 32, "Ciel", 0x00ffffffu);
    unsigned lit = 0;
    for (unsigned i = 0; i < 32 * 16; i++)
        lit += pixels[i] == 0x00ffffffu;
    if (drawn != 32 || !lit)
        return 32;
    return 0;
}

int main(void)
{
    int rc;
    if ((rc = test_ini()) || (rc = test_json()) || (rc = test_xml()) || (rc = test_font()))
        return rc;
    return 0;
}
