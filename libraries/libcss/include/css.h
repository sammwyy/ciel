#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CSS_TRANSPARENT UINT32_MAX
/* Colors are RGB with inverse opacity in the high byte (zero = opaque). */
enum { CSS_INLINE, CSS_BLOCK, CSS_NONE, CSS_FLEX, CSS_GRID };
enum { CSS_LEFT, CSS_CENTER, CSS_RIGHT };
enum { CSS_START, CSS_MIDDLE, CSS_END, CSS_BETWEEN, CSS_AROUND, CSS_STRETCH };
enum { CSS_PX, CSS_PERCENT, CSS_EM, CSS_VH, CSS_VW };
enum { CSS_REPEAT_X = 1, CSS_REPEAT_Y = 2, CSS_CENTER_X = 4, CSS_CENTER_Y = 8 };
typedef unsigned (*css_image_fn)(void *ctx, const char *url);
typedef struct { uint16_t value; uint8_t unit; } css_length_t;
int css_pixels(css_length_t length, int parent, int font, int width, int height);
typedef struct {
    uint32_t color, background;
    uint8_t display, align, size, margin, padding;
    bool bold, italic, underline, pre;
    css_length_t width, max_width, height, min_height, gap, row_gap, min_track;
    css_length_t inset[4], outer[4];
    uint8_t columns, tracks[12], justify, items, grow;
    uint16_t fixed[12];
    bool column, wrap, auto_margin;
    uint32_t border_color[4];
    uint8_t border[4], dotted, line, pattern, floating, vertical;
    unsigned image;
    uint32_t gradient_end;
    int8_t order;
    bool gradient, clip_text, fixed_position, absolute, inert, full_row;
    bool no_marker, offscreen, mono, nowrap, margin_set, collapse;
} css_style_t;
typedef struct {
    const char *tag, *id, *classes;
} css_element_t;
typedef struct {
    char selector[64];
    unsigned specificity;
    uint64_t mask;
    uint16_t min_width, max_width;
    uint8_t sides, borders;
    char background_var[24], paint_var[24];
    uint32_t paint_start, paint_end;
    css_style_t values;
} css_rule_t;
typedef struct {
    css_rule_t *rules;
    unsigned capacity, count;
} css_sheet_t;

/* Parse writable NUL-terminated CSS in place. No source pointers are kept.
 * Append in source order; false means the caller's rule array filled up. */
bool css_parse(css_sheet_t *sheet, char *source);
/* The callback interns background URLs while parsing. Zero means no image. */
bool css_parse_images(css_sheet_t *sheet, char *source, css_image_fn image, void *ctx);
/* Supply inherited values and tag defaults in style. Path runs root to leaf.
 * Optional inline declarations are writable and take precedence. */
void css_apply(const css_sheet_t *sheet, const css_element_t *path, unsigned depth,
               char *inline_style, css_style_t *style);
/* Evaluate width queries at layout time so a resize needs no reparse. */
void css_apply_viewport(const css_sheet_t *sheet, const css_element_t *path, unsigned depth,
                        char *inline_style, css_style_t *style, unsigned width);

#ifdef __cplusplus
}
#endif
