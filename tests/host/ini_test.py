"""Exercise libini incremental parser, strict manifest mode, fd reader and writer."""
from pathlib import Path
import subprocess
import tempfile


with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "initest"
    subprocess.run([
        "cc", "-Wall", "-Werror", "-Os", "-Ilibraries/libini/include",
        "libraries/libini/ini.c", "-x", "c", "-", "-o", exe,
    ], check=True, input=b"""
#include <fcntl.h>
#include <ini.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct { char out[2048]; size_t used; unsigned sections, entries; int abort_at; } log_t;

static int on_sec(void *ctx, const char *sec, unsigned line) {
    log_t *l = ctx;
    l->sections++;
    int n = snprintf(l->out + l->used, sizeof(l->out) - l->used, "[%s]@%u\\n", sec, line);
    l->used += (size_t)n;
    return 0;
}

static int on_ent(void *ctx, const char *sec, const char *k, const char *v, unsigned line) {
    log_t *l = ctx;
    l->entries++;
    if (l->abort_at && (int)l->entries == l->abort_at)
        return 1;
    int n = snprintf(l->out + l->used, sizeof(l->out) - l->used, "%s:%s=%s@%u\\n", sec, k, v, line);
    l->used += (size_t)n;
    return 0;
}

typedef struct { const char *p; size_t n, pos; } chunk1_t;
static int read1(void *ctx, void *dst, unsigned count) {
    chunk1_t *c = ctx;
    if (c->pos >= c->n) return 0;
    (void)count;
    *(char *)dst = c->p[c->pos++];
    return 1;
}

typedef struct { char buf[2048]; size_t used; } out_t;
static int write_mem(void *ctx, const void *src, unsigned n) {
    out_t *o = ctx;
    if (o->used + n >= sizeof(o->buf)) return -1;
    memcpy(o->buf + o->used, src, n);
    o->used += n;
    o->buf[o->used] = 0;
    return 0;
}

int main(int argc, char **argv) {
    /* 1. BOM + CRLF + comments + trimming + 1-byte incremental chunks */
    const char *sample =
        "\\xef\\xbb\\xbf# leading comment\\r\\n"
        "global = one=two\\r\\n"
        "  ; indented comment\\n"
        " [ app ] \\r\\n"
        "  id = org.ciel.demo  \\n"
        "empty = \\n"
        "[empty_sec]";
    char scratch[128];
    log_t l = {0};
    chunk1_t c = {sample, strlen(sample), 0};
    ciel_ini_handler_t h = {&l, on_sec, on_ent};
    if (ciel_ini_read(read1, &c, 4096, 0, h, scratch, sizeof(scratch)) != CIEL_INI_OK)
        return 1;
    const char *want =
        ":global=one=two@2\\n"
        "[app]@4\\n"
        "app:id=org.ciel.demo@5\\n"
        "app:empty=@6\\n"
        "[empty_sec]@7\\n";
    if (strcmp(l.out, want)) {
        fprintf(stderr, "got:\\n%s\\nwant:\\n%s\\n", l.out, want);
        return 2;
    }

    /* 2. Strict mode rejects padded keys/sections, accepts exact manifest */
    const char *strict_ok = "[app]\\nid=org.ciel.ed\\nname=Text Editor\\n";
    l = (log_t){0};
    if (ciel_ini_parse(strict_ok, strlen(strict_ok), CIEL_INI_STRICT, h, scratch, sizeof(scratch)))
        return 3;
    if (l.sections != 1 || l.entries != 2)
        return 4;
    const char *bad_cases[] = {
        " [app]\\n",
        "[app] \\n",
        "[a[b]]\\n",
        "[]\\n",
        "noequals\\n",
        "=val\\n",
        "key =val\\n",
    };
    for (size_t i = 0; i < sizeof(bad_cases) / sizeof(*bad_cases); i++) {
        if (ciel_ini_parse(bad_cases[i], strlen(bad_cases[i]), CIEL_INI_STRICT, h, scratch, sizeof(scratch)) != CIEL_INI_ERR_SYNTAX)
            return 10 + (int)i;
    }
    /* Embedded NUL */
    if (ciel_ini_parse("a=b\\0c\\n", 6, 0, h, scratch, sizeof(scratch)) != CIEL_INI_ERR_SYNTAX)
        return 20;
    /* Overlong line */
    if (ciel_ini_parse("key=0123456789\\n", 15, 0, h, scratch, 8) != CIEL_INI_ERR_OVERFLOW)
        return 21;
    /* Callback abort */
    l = (log_t){.abort_at = 2};
    if (ciel_ini_parse(strict_ok, strlen(strict_ok), 0, h, scratch, sizeof(scratch)) != CIEL_INI_ERR_ABORT)
        return 22;

    /* 3. Writer + round-trip through ciel_ini_read_fd preserving fd offset */
    out_t o = {0};
    ciel_ini_writer_t w;
    ciel_ini_writer_init(&w, write_mem, &o);
    if (ciel_ini_write_comment(&w, "Ciel config") ||
        ciel_ini_write_section(&w, "audio") ||
        ciel_ini_write_int(&w, "volume", 75) ||
        ciel_ini_write_int(&w, "gain", -625) ||
        ciel_ini_write_int(&w, "min", INT64_MIN) ||
        ciel_ini_write_bool(&w, "muted", 0) ||
        ciel_ini_write_bool(&w, "enabled", 1) ||
        ciel_ini_write_pair(&w, "device", "default") ||
        ciel_ini_writer_flush(&w))
        return 30;
    if (!ciel_ini_write_section(&w, "bad]sec") || !ciel_ini_write_pair(&w, "a=b", "c") ||
        !ciel_ini_write_pair(&w, "k", "v\\nx"))
        return 31;

    int fd = open(argv[1], O_RDWR | O_CREAT | O_TRUNC, 0600);
    if (fd < 0 || write(fd, o.buf, o.used) != (ssize_t)o.used || lseek(fd, 5, SEEK_SET) != 5)
        return 32;
    l = (log_t){0};
    if (ciel_ini_read_fd(fd, 4096, CIEL_INI_STRICT, h) != CIEL_INI_OK ||
        lseek(fd, 0, SEEK_CUR) != 5 || l.sections != 1 || l.entries != 6)
        return 33;
    if (!strstr(l.out, "audio:min=-9223372036854775808@5") ||
        !strstr(l.out, "audio:muted=false@6") ||
        !strstr(l.out, "audio:enabled=true@7"))
        return 34;
    close(fd);
    return 0;
}
""")
    subprocess.run([exe, Path(tmp) / "test.ini"], check=True)
    print("libini incremental parser, strict mode, fd reader and writer: OK")
