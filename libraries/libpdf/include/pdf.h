#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
typedef struct pdf pdf_t;
enum { PDF_OK, PDF_PARTIAL, PDF_INVALID = -1, PDF_ENCRYPTED = -2, PDF_LIMIT = -3, PDF_ABORT = -4 };
enum { PDF_TEXT, PDF_RECT, PDF_JPEG, PDF_RGB, PDF_GRAY };
enum { PDF_BOLD = 1, PDF_ITALIC = 2 };
typedef struct {
    int type, x, y, width, height;
    uint32_t color;
    unsigned flags, bytes, image_width, image_height;
    const void *data;
} pdf_item_t;
typedef int (*pdf_emit_fn)(void *ctx, const pdf_item_t *item);

/* The source must remain readable and unchanged until pdf_close. Pages
 * are zero-based. Coordinates are points from the top left, text is UTF-8.
 * Item data is borrowed during emit. Return nonzero to abort rendering. */
int pdf_open(pdf_t **out, const void *data, unsigned bytes);
unsigned pdf_pages(const pdf_t *pdf);
int pdf_render(const pdf_t *pdf, unsigned page, unsigned *width, unsigned *height,
               pdf_emit_fn emit, void *ctx);
void pdf_close(pdf_t *pdf);
#ifdef __cplusplus
}
#endif
