#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { OFFICE_DOCX = 1, OFFICE_ODT };
enum { OFFICE_TEXT, OFFICE_PARAGRAPH, OFFICE_BREAK, OFFICE_PAGE, OFFICE_TAB, OFFICE_IMAGE };
enum { OFFICE_BOLD = 1, OFFICE_ITALIC = 2, OFFICE_UNDERLINE = 4, OFFICE_BULLET = 8 };
enum { OFFICE_LEFT, OFFICE_CENTER, OFFICE_RIGHT };
typedef struct {
    uint32_t color;
    unsigned char points, flags, align;
} office_style_t;

/* UTF-8 text is borrowed, length-delimited and may arrive in chunks.
 * OFFICE_IMAGE carries the embedded relationship ID or ODT picture path.
 * Return nonzero to stop. Commit results only on a positive format code:
 * XML validation or a ZIP checksum can fail after events were delivered. */
typedef int (*office_emit_fn)(void *ctx, unsigned event, office_style_t style,
                              const char *text, unsigned bytes);
int office_read(int fd, office_emit_fn emit, void *ctx);
/* Optional pass over embedded pictures. The ID matches OFFICE_IMAGE. No
 * network or filesystem lookups. Data is borrowed for the callback. */
typedef int (*office_picture_fn)(void *ctx, const char *id, const void *data, unsigned bytes);
int office_pictures(int fd, office_picture_fn picture, void *ctx);

#ifdef __cplusplus
}
#endif
