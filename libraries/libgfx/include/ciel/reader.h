#pragma once
#include <ciel/canvas.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    const char *text;
    unsigned bytes;
    int x, w, size, fraction;
    bool bold, italic, mono;
    unsigned scale; /* horizontal scale in 64ths, zero for natural width */
} reader_run_t;
void reader_open(void);
/* Return the advance in 1/64 pixels of the prefix that fits a pixel limit. */
int reader_fit(const char *s, unsigned bytes, int size, bool bold, bool mono, int limit, unsigned *used);
void reader_paint(ciel_canvas_t *c, const reader_run_t *run, int y, uint32_t color);
#ifdef __cplusplus
}
#endif
