#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
enum {
    CIEL_JSON_OK = 0,
    CIEL_JSON_ERR_SYNTAX = -1,
    CIEL_JSON_ERR_EOF = -2,
    CIEL_JSON_ERR_DEPTH = -3,
    CIEL_JSON_ERR_OVERFLOW = -4,
    CIEL_JSON_ERR_IO = -5,
    CIEL_JSON_ERR_ABORT = -6,
    CIEL_JSON_ERR_STATE = -7,
};

enum { CIEL_JSON_MAX_DEPTH = 64 };

/* Borrowed buffers are NUL-terminated at data[len] and valid only during the
 * callback. Decoded strings may contain embedded NUL bytes; use len. Return
 * zero to continue or nonzero to abort with CIEL_JSON_ERR_ABORT. */
typedef struct {
    void *ctx;
    int (*null_val)(void *ctx);
    int (*bool_val)(void *ctx, int value);
    int (*number)(void *ctx, const char *text, size_t len);
    int (*string)(void *ctx, const char *text, size_t len);
    int (*key)(void *ctx, const char *text, size_t len);
    int (*begin_object)(void *ctx);
    int (*end_object)(void *ctx);
    int (*begin_array)(void *ctx);
    int (*end_array)(void *ctx);
} ciel_json_handler_t;

typedef struct {
    ciel_json_handler_t handler;
    char *scratch;
    size_t cap, used;
    uint8_t stack[CIEL_JSON_MAX_DEPTH / 8];
    uint8_t depth, state, sub, is_key;
    uint8_t utf8_need, lit_kind, lit_pos;
    uint16_t u_val, hi_surr;
    uint32_t utf8_cp, utf8_min;
    int error;
} ciel_json_parser_t;

typedef int (*ciel_json_read_fn)(void *ctx, void *dst, unsigned count);
typedef int (*ciel_json_write_fn)(void *ctx, const void *src, unsigned count);

void ciel_json_parser_init(ciel_json_parser_t *p, ciel_json_handler_t handler,
                           char *scratch, size_t scratch_cap);
int ciel_json_feed(ciel_json_parser_t *p, const char *data, size_t len);
int ciel_json_finish(ciel_json_parser_t *p);
int ciel_json_parse(const char *data, size_t len, ciel_json_handler_t handler,
                    char *scratch, size_t scratch_cap);
int ciel_json_read(ciel_json_read_fn read, void *io_ctx, size_t max_bytes,
                   ciel_json_handler_t handler, char *scratch, size_t scratch_cap);

int ciel_json_parse_int(const char *text, size_t len, int64_t *out);
int ciel_json_parse_double(const char *text, size_t len, double *out);

typedef struct {
    ciel_json_write_fn write;
    void *ctx;
    uint8_t stack[CIEL_JSON_MAX_DEPTH / 8];
    uint8_t depth, expect;
    unsigned used;
    int error;
    char buf[256];
} ciel_json_writer_t;

void ciel_json_writer_init(ciel_json_writer_t *w, ciel_json_write_fn write, void *ctx);
int ciel_json_begin_object(ciel_json_writer_t *w);
int ciel_json_end_object(ciel_json_writer_t *w);
int ciel_json_begin_array(ciel_json_writer_t *w);
int ciel_json_end_array(ciel_json_writer_t *w);
int ciel_json_key(ciel_json_writer_t *w, const char *key);
int ciel_json_key_n(ciel_json_writer_t *w, const char *key, size_t len);
int ciel_json_string(ciel_json_writer_t *w, const char *text);
int ciel_json_string_n(ciel_json_writer_t *w, const char *text, size_t len);
int ciel_json_int(ciel_json_writer_t *w, int64_t value);
int ciel_json_uint(ciel_json_writer_t *w, uint64_t value);
int ciel_json_bool(ciel_json_writer_t *w, int value);
int ciel_json_null(ciel_json_writer_t *w);
int ciel_json_raw_number(ciel_json_writer_t *w, const char *text, size_t len);
int ciel_json_writer_flush(ciel_json_writer_t *w);
int ciel_json_writer_finish(ciel_json_writer_t *w);
#ifdef __cplusplus
}
#endif
