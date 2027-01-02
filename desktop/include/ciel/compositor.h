#ifndef CIEL_COMPOSITOR_H
#define CIEL_COMPOSITOR_H

#include <ciel/types.h>
#include <ciel/gfx/graphics.h>
#include <uapi/ciel/desktop.h>

#define FRAME_MS 16u
extern ciel_frame_stats_t frame_stats;

/* Present the cursor and optionally repaint damaged windows or the full scene. */
void compositor_present(bool repaint, bool full);
void compositor_render_band(rect_t band);
void compositor_present_custom(void (*paint)(void *ctx, rect_t band), void *ctx, rect_t area);
rect_t compositor_move_window(rect_t src, int dx, int dy);

#endif
