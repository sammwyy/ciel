"""Exercise libjson RFC 8259 incremental parser (1-byte chunks), escapes, UTF-8, numbers and writer."""
import json
from pathlib import Path
import subprocess
import tempfile


with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "jsontest"
    subprocess.run([
        "cc", "-Wall", "-Werror", "-Os", "-Ilibraries/libjson/include",
        "libraries/libjson/json.c", "-x", "c", "-", "-o", exe,
    ], check=True, input=rb"""
#include <json.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { char buf[4096]; size_t used; } out_t;
static int emit(void *ctx, const void *src, unsigned n) {
    out_t *o = ctx;
    if (o->used + n >= sizeof(o->buf)) return -1;
    memcpy(o->buf + o->used, src, n);
    o->used += n;
    o->buf[o->used] = 0;
    return 0;
}

static int on_null(void *ctx) { return ciel_json_null(ctx); }
static int on_bool(void *ctx, int v) { return ciel_json_bool(ctx, v); }
static int on_num(void *ctx, const char *s, size_t n) { return ciel_json_raw_number(ctx, s, n); }
static int on_str(void *ctx, const char *s, size_t n) { return ciel_json_string_n(ctx, s, n); }
static int on_key(void *ctx, const char *s, size_t n) { return ciel_json_key_n(ctx, s, n); }
static int on_bo(void *ctx) { return ciel_json_begin_object(ctx); }
static int on_eo(void *ctx) { return ciel_json_end_object(ctx); }
static int on_ba(void *ctx) { return ciel_json_begin_array(ctx); }
static int on_ea(void *ctx) { return ciel_json_end_array(ctx); }

static int roundtrip_1byte(const char *in, size_t in_len, char *out, size_t out_cap) {
    out_t o = {0};
    ciel_json_writer_t w;
    ciel_json_writer_init(&w, emit, &o);
    ciel_json_handler_t h = {&w, on_null, on_bool, on_num, on_str, on_key, on_bo, on_eo, on_ba, on_ea};
    char scratch[512];
    ciel_json_parser_t p;
    ciel_json_parser_init(&p, h, scratch, sizeof(scratch));
    for (size_t i = 0; i < in_len; i++) {
        int rc = ciel_json_feed(&p, in + i, 1);
        if (rc) return rc;
    }
    int rc = ciel_json_finish(&p);
    if (rc) return rc;
    rc = ciel_json_writer_finish(&w);
    if (rc) return rc;
    if (o.used >= out_cap) return -99;
    memcpy(out, o.buf, o.used + 1);
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "echo")) {
        char in[4096], out[4096];
        size_t n = fread(in, 1, sizeof(in), stdin);
        int rc = roundtrip_1byte(in, n, out, sizeof(out));
        if (rc) return -rc;
        fwrite(out, 1, strlen(out), stdout);
        return 0;
    }

    /* 1. Surrogate pair + embedded NUL + control escapes + numbers */
    const char *doc =
        " { \"emoji\": \"\\uD83D\\uDE00\", \"nul\": \"a\\u0000b\", "
        "\"esc\": \"\\\"\\\\\\/\\b\\f\\n\\r\\t\\u001f\", "
        "\"nums\": [0, -0, 42, -9223372036854775808, 3.14159, -1e+10, 2.5E-3], "
        "\"flags\": [true, false, null], \"empty\": [{}, []] } ";
    char out[2048];
    if (roundtrip_1byte(doc, strlen(doc), out, sizeof(out)) != 0)
        return 1;
    if (!strstr(out, "\"emoji\":\"\xf0\x9f\x98\x80\"") ||
        !strstr(out, "\"nul\":\"a\\u0000b\"") ||
        !strstr(out, "\"flags\":[true,false,null]"))
        return 2;

    /* 2. Number helpers */
    int64_t iv = 0;
    double dv = 0;
    if (ciel_json_parse_int("-9223372036854775808", 20, &iv) || iv != INT64_MIN) return 3;
    if (ciel_json_parse_int("9223372036854775807", 19, &iv) || iv != INT64_MAX) return 4;
    if (ciel_json_parse_int("9223372036854775808", 19, &iv) != CIEL_JSON_ERR_OVERFLOW) return 5;
    if (ciel_json_parse_int("3.14", 4, &iv) != CIEL_JSON_ERR_SYNTAX) return 6;
    if (ciel_json_parse_double("-1.25e2", 7, &dv) || dv != -125.0) return 7;

    /* 3. Strict RFC 8259 rejections */
    const char *bad[] = {
        "", "   ", "true false", "[1,]", "{\"a\":1,}", "{1:2}",
        "01", "-01", "+1", "1.", ".5", "1e", "1e+", "-",
        "\"raw\nnewline\"", "\"\\x20\"", "\"\\u123\"", "\"\\uD800\"",
        "\"\\uDC00\"", "\"\\uD800a\"", "\"\\uD800\\u0041\"",
        "\"\xc0\x80\"", "\"\xed\xa0\x80\"", "\"\xff\"",
        "NaN", "Infinity", "tru", "fals", "nul", "[", "{", "[}", "{]",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); i++) {
        if (roundtrip_1byte(bad[i], strlen(bad[i]), out, sizeof(out)) == 0) {
            fprintf(stderr, "accepted invalid case %zu: %s\n", i, bad[i]);
            return 20 + (int)i;
        }
    }

    /* 4. Depth limit: 64 OK, 65 rejected with CIEL_JSON_ERR_DEPTH */
    char deep64[129], deep65[131];
    memset(deep64, '[', 64); memset(deep64 + 64, ']', 64); deep64[128] = 0;
    memset(deep65, '[', 65); memset(deep65 + 65, ']', 65); deep65[130] = 0;
    if (roundtrip_1byte(deep64, 128, out, sizeof(out)) != 0) return 60;
    if (roundtrip_1byte(deep65, 130, out, sizeof(out)) != CIEL_JSON_ERR_DEPTH) return 61;

    /* 5. Writer direct API & invalid state checks */
    out_t o = {0};
    ciel_json_writer_t w;
    ciel_json_writer_init(&w, emit, &o);
    if (ciel_json_begin_object(&w) ||
        ciel_json_key(&w, "id") || ciel_json_int(&w, -42) ||
        ciel_json_key(&w, "big") || ciel_json_uint(&w, UINT64_MAX) ||
        ciel_json_key(&w, "ok") || ciel_json_bool(&w, 1) ||
        ciel_json_end_object(&w) || ciel_json_writer_finish(&w))
        return 70;
    if (strcmp(o.buf, "{\"id\":-42,\"big\":18446744073709551615,\"ok\":true}"))
        return 71;
    ciel_json_writer_init(&w, emit, &o);
    if (ciel_json_begin_object(&w) || ciel_json_int(&w, 1) != CIEL_JSON_ERR_STATE)
        return 72;
    return 0;
}
""")
    subprocess.run([exe], check=True)
    sample = {
        "name": "Ciel OS",
        "ram_mib": 8,
        "unicode": "café 日本語 😀",
        "controls": "line1\n\t\"slash\\end\x01",
        "nested": [{"a": [True, False, None, -0, 0, 1234567890123456, 1.5e-4]}, {}],
    }
    raw = json.dumps(sample, ensure_ascii=False).encode("utf-8")
    res = subprocess.run([exe, "echo"], input=raw, stdout=subprocess.PIPE, check=True)
    assert json.loads(res.stdout.decode("utf-8")) == sample
    print("libjson RFC 8259 incremental parser, UTF-8/surrogates, numbers and writer: OK")
