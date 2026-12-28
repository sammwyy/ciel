#ifndef CIEL_WM_TILES_H
#define CIEL_WM_TILES_H

#include <ciel/gfx/graphics.h>
#include <uapi/ciel/desktop.h>

typedef struct tile_surface tile_surface_t;

tile_surface_t *tiles_create(unsigned width, unsigned height);
void tiles_free(tile_surface_t *surface);
void tiles_cancel(tile_surface_t *surface);
size_t tiles_bytes(const tile_surface_t *surface);
bool tiles_put_limited(tile_surface_t *surface, const ciel_gui_tile_t *tile,
                       const uint32_t *pixels, size_t limit);
static inline bool tiles_put(tile_surface_t *s, const ciel_gui_tile_t *t, const uint32_t *pixels)
{
    return tiles_put_limited(s, t, pixels, (size_t)-1);
}
unsigned tiles_commit(tile_surface_t *surface, rect_t client, void (*damage)(rect_t));
void tiles_draw(const tile_surface_t *surface, rect_t client, rect_t clip, const fb_info_t *fb);
void tiles_preview(const tile_surface_t *surface, rect_t client, rect_t clip, const fb_info_t *fb);
rect_t tiles_solid_area(const tile_surface_t *surface);

#endif
