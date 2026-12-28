#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
enum {
    XML_OK = 0,
    XML_ERR_SYNTAX = -1,
    XML_ERR_EOF = -2,
    XML_ERR_MISMATCH = -3,
    XML_ERR_DEPTH = -4,
    XML_ERR_OVERFLOW = -5,
    XML_ERR_DTD = -6,
    XML_ERR_IO = -7,
    XML_ERR_ABORT = -8,
    XML_ERR_STATE = -9,
};

enum { XML_MAX_DEPTH = 64 };

/* Borrowed NUL-terminated UTF-8 strings valid only for the duration of the
 * callback. Text may be delivered in multiple chunks (including across CDATA
 * and entity boundaries). Return zero to continue or nonzero to abort. */
typedef struct {
    void *ctx;
    int (*start_element)(void *ctx, const char *name);
    int (*attribute)(void *ctx, const char *name, const char *value, size_t len);
    int (*end_element)(void *ctx, const char *name);
    int (*text)(void *ctx, const char *data, size_t len);
} xml_handler_t;

typedef struct {
    xml_handler_t handler;
    char *scratch;
    size_t cap, stack_top, tok_len, attr_off;
    uint16_t frame_off[XML_MAX_DEPTH];
    uint16_t frame_len[XML_MAX_DEPTH];
    uint8_t depth, state, ret_state, sub, quote;
    uint8_t saw_root, saw_cr, bom_pos, bom_done, has_prolog;
    uint8_t utf8_need, ent_len, cdata_end;
    uint8_t bom_buf[3];
    char ent[16];
    uint32_t utf8_cp, utf8_min;
    int error;
} xml_parser_t;

typedef int (*xml_read_fn)(void *ctx, void *dst, unsigned count);

void xml_parser_init(xml_parser_t *p, xml_handler_t handler,
                          char *scratch, size_t scratch_cap);
int xml_feed(xml_parser_t *p, const char *data, size_t len);
int xml_finish(xml_parser_t *p);
int xml_parse(const char *data, size_t len, xml_handler_t handler,
                   char *scratch, size_t scratch_cap);
int xml_read(xml_read_fn read, void *io_ctx, size_t max_bytes,
                  xml_handler_t handler, char *scratch, size_t scratch_cap);
#ifdef __cplusplus
}
#endif
