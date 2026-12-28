#pragma once
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct { const char *data; size_t size; } html_span_t;
typedef enum { HTML_START, HTML_END, HTML_TEXT, HTML_RAW } html_kind_t;
typedef struct {
    html_kind_t kind;
    char tag[32];
    html_span_t attributes, text;
    bool empty;
} html_token_t;

/* Pull tokens from a NUL-terminated document. Spans borrow the source.
 * HTML_RAW includes the opening attributes and entire script/style/title
 * or textarea content. Comments and declarations are skipped. */
bool html_next(const char **cursor, html_token_t *token);
/* Decode text or an attribute to UTF-8. No truncated values on failure. */
bool html_decode(html_span_t span, char *out, size_t capacity);
bool html_attribute(const html_token_t *token, const char *key, char *out, size_t capacity);

#ifdef __cplusplus
}
#endif
