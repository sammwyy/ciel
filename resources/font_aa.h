#ifndef CIEL_FONT_AA_H
#define CIEL_FONT_AA_H

#include <stdint.h>

typedef struct {
    uint8_t  advance; /* horizontal advance in pixels                       */
    int8_t   xoff;    /* horizontal bearing from cursor x                   */
    uint8_t  yoff;    /* top row inside the 16-pixel line box               */
    uint8_t  width;   /* tight bitmap width in pixels                       */
    uint8_t  height;  /* tight bitmap height in pixels                      */
    uint8_t  pad;
    uint16_t offset;  /* byte offset into face->pixels (4bpp, 2 px / byte)  */
} font_aa_glyph_t;

typedef struct {
    const font_aa_glyph_t *glyphs; /* 256 entries, indexed by Latin-1 code  */
    const uint8_t         *pixels; /* packed 4-bit alpha, high nibble first */
    uint8_t                height; /* line height in pixels (16)            */
    uint8_t                mono;   /* non-zero if fixed 8-pixel advance     */
} font_aa_face_t;

extern const font_aa_face_t font_aa_ui;
extern const font_aa_face_t font_aa_ui_bold;
extern const font_aa_face_t font_aa_mono;

#endif /* CIEL_FONT_AA_H */
