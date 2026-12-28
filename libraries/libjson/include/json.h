#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
enum {
    JSON_OK = 0,
    JSON_ERR_SYNTAX = -1,
    JSON_ERR_EOF = -2,
    JSON_ERR_DEPTH = -3,
    JSON_ERR_OVERFLOW = -4,
    JSON_ERR_IO = -5,
    JSON_ERR_ABORT = -6,
    JSON_ERR_STATE = -7,
};

enum { JSON_MAX_DEPTH = 64 };

/* Borrowed buffers are NUL-terminated at data[len] and valid only during the
 * callback. Decoded strings may contain embedded NUL bytes; use len. Return
 * zero to continue or nonzero to abort with JSON_ERR_ABORT. */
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
} json_handler_t;

typedef struct {
    json_handler_t handler;
    char *scratch;
    size_t cap, used;
    uint8_t stack[JSON_MAX_DEPTH / 8];
    uint8_t depth, state, sub, is_key;
    uint8_t utf8_need, lit_kind, lit_pos;
    uint16_t u_val, hi_surr;
    uint32_t utf8_cp, utf8_min;
    int error;
} json_parser_t;

typedef int (*json_read_fn)(void *ctx, void *dst, unsigned count);
typedef int (*json_write_fn)(void *ctx, const void *src, unsigned count);

void json_parser_init(json_parser_t *p, json_handler_t handler,
                           char *scratch, size_t scratch_cap);
int json_feed(json_parser_t *p, const char *data, size_t len);
int json_finish(json_parser_t *p);
int json_parse(const char *data, size_t len, json_handler_t handler,
                    char *scratch, size_t scratch_cap);
int json_read(json_read_fn read, void *io_ctx, size_t max_bytes,
                   json_handler_t handler, char *scratch, size_t scratch_cap);

int json_parse_int(const char *text, size_t len, int64_t *out);
int json_parse_double(const char *text, size_t len, double *out);

typedef struct {
    json_write_fn write;
    void *ctx;
    uint8_t stack[JSON_MAX_DEPTH / 8];
    uint8_t depth, expect;
    unsigned used;
    int error;
    char buf[256];
} json_writer_t;

void json_writer_init(json_writer_t *w, json_write_fn write, void *ctx);
int json_begin_object(json_writer_t *w);
int json_end_object(json_writer_t *w);
int json_begin_array(json_writer_t *w);
int json_end_array(json_writer_t *w);
int json_key(json_writer_t *w, const char *key);
int json_key_n(json_writer_t *w, const char *key, size_t len);
int json_string(json_writer_t *w, const char *text);
int json_string_n(json_writer_t *w, const char *text, size_t len);
int json_int(json_writer_t *w, int64_t value);
int json_uint(json_writer_t *w, uint64_t value);
int json_bool(json_writer_t *w, int value);
int json_null(json_writer_t *w);
int json_raw_number(json_writer_t *w, const char *text, size_t len);
int json_writer_flush(json_writer_t *w);
int json_writer_finish(json_writer_t *w);
#ifdef __cplusplus
}
#endif
