#include <ciel/api.h>
#include <stdlib.h>
#include <string.h>
#include "raster.h"

extern const uint8_t font8x16[256][16];

object_t *bitmap(int w, int h)
{
    if (w < 1 || h < 1 || w > 4096 || h > 4096 || w*h > 1024*1024)
        return NULL;
    object_t *b = calloc(1, sizeof(*b) + w*h*4);
    if (b)
        *b = (object_t){BITMAP, w, h, 0, (unsigned *)(b + 1), 0};
    return b;
}

void fill(dc_t *dc, int x, int y, int w, int h, unsigned color)
{
    object_t *b = dc->items[BITMAP];
    if (!b || x >= b->width || y >= b->height || w <= 0 || h <= 0 || x <= -w || y <= -h)
        return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (w > b->width - x) w = b->width - x;
    if (h > b->height - y) h = b->height - y;
    for (int j = 0; j < h; j++) {
        unsigned *row = b->pixels + (y + j)*b->width + x;
        for (int i = 0; i < w; i++)
            row[i] = color;
    }
}

void label(dc_t *dc, int x, int y, const char *text, int count)
{
    object_t *font = dc->items[FONT];
    int w = font ? font->width : 8, h = font ? font->height : 16;
    if (!dc->items[BITMAP] || x < -65536 || y < -65536 || y > 4096)
        return;
    for (int k = 0; k < count && x < dc->items[BITMAP]->width; k++, x += w) {
        const uint8_t *glyph = font8x16[(unsigned char)text[k]];
        if (!dc->transparent)
            fill(dc, x, y, w, h, dc->background);
        for (int j = 0; j < h; j++)
            for (int i = 0; i < w; i++)
                if (glyph[16*j/h] & (128 >> (8*i/w)))
                    fill(dc, x + i, y + j, 1, 1, dc->text);
    }
}

int present(int handle, const object_t *b)
{
    unsigned tile[CIEL_GUI_TILE_MAX_WIDTH * CIEL_GUI_TILE_MAX_HEIGHT];
    if (!b || ciel_gui_surface_update(handle, CIEL_FRAME_BEGIN))
        return 0;
    for (int y = 0; y < b->height;) {
        int h = b->height - y;
        if (h > (int)CIEL_GUI_TILE_MAX_HEIGHT) h = CIEL_GUI_TILE_MAX_HEIGHT;
        for (int x = 0; x < b->width;) {
            int w = b->width - x;
            if (w > (int)CIEL_GUI_TILE_MAX_WIDTH) w = CIEL_GUI_TILE_MAX_WIDTH;
            for (int j = 0; j < h; j++)
                memcpy(tile + w*j, b->pixels + (y+j)*b->width + x, w*4);
            if (ciel_gui_surface_tile(handle, x, y, w, h, tile)) {
                ciel_gui_surface_update(handle, CIEL_FRAME_CANCEL);
                return 0;
            }
            x += w;
        }
        y += h;
    }
    return !ciel_gui_surface_update(handle, CIEL_FRAME_COMMIT);
}
