#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CSS_TRANSPARENT UINT32_MAX
enum { CSS_INLINE, CSS_BLOCK, CSS_NONE };
enum { CSS_LEFT, CSS_CENTER, CSS_RIGHT };
typedef struct {
    uint32_t color, background;
    uint8_t display, align, size, margin, padding;
    bool bold, italic, underline, pre;
} css_style_t;
typedef struct {
    const char *tag, *id, *classes;
} css_element_t;
typedef struct {
    char selector[64];
    unsigned specificity, mask;
    css_style_t values;
} css_rule_t;
typedef struct {
    css_rule_t *rules;
    unsigned capacity, count;
} css_sheet_t;

/* Parse writable NUL-terminated CSS in place. No source pointers are kept.
 * Append in source order; false means the caller's rule array filled up. */
bool css_parse(css_sheet_t *sheet, char *source);
/* Supply inherited values and tag defaults in style. Path runs root to leaf.
 * Optional inline declarations are writable and take precedence. */
void css_apply(const css_sheet_t *sheet, const css_element_t *path, unsigned depth,
               char *inline_style, css_style_t *style);

#ifdef __cplusplus
}
#endif
