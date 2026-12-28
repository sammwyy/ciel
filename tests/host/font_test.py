"""Exercise standalone libfont PSF2 loading, metrics, measurement and clipped composition."""
from pathlib import Path
import subprocess
import tempfile


with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "fonttest"
    subprocess.run([
        "cc", "-Wall", "-Werror", "-Os",
        "-Ilibraries/libfont/include", "-Ilibraries/libc/include", "-Isdk/include/uapi",
        "libraries/libfont/font.c", "libraries/libc/text.c", "resources/font8x16.c",
        "-x", "c", "-", "-o", exe,
    ], check=True, input=b"""
#include <ciel/errors.h>
#include <font.h>
#include <string.h>

int main(void) {
    ciel_font_metrics_t m = {0};
    ciel_font_metrics(NULL, &m);
    if (m.width != 8 || m.height != 16 || m.ascent + m.descent != 16)
        return 1;
    /* Combining acute after 'e' stays one cluster (8 px). */
    const char *s = "Ae\\xcc\\x81!";
    if (ciel_font_measure(NULL, s, 64) != 24 || ciel_font_measure(NULL, s, 1) != 8)
        return 2;

    /* Valid PSF2 with 1 glyph mapped to 'X' and U+00E9. */
    unsigned char psf[32 + 16 + 5] = {
        0x72, 0xb5, 0x4a, 0x86, 0, 0, 0, 0,
        32, 0, 0, 0, 1, 0, 0, 0,
        1, 0, 0, 0, 16, 0, 0, 0,
        16, 0, 0, 0, 8, 0, 0, 0,
        0xff, 0x81, 0x81, 0x81, 0x81, 0x81, 0x81, 0x81,
        0x81, 0x81, 0x81, 0x81, 0x81, 0x81, 0x81, 0xff,
        'X', 0xc3, 0xa9, 0xff, 0
    };
    ciel_glyph_map_t map[8];
    ciel_font_t font;
    if (ciel_font_psf2(&font, psf, sizeof(psf) - 1, map, 8))
        return 3;
    const uint8_t *gx = ciel_font_glyph(&font, 'X');
    if (gx[0] != 0xff || gx[1] != 0x81 || ciel_font_glyph(&font, 0xe9) != gx)
        return 4;
    if (ciel_font_glyph(&font, 0x2603) != ciel_font_glyph(NULL, '?'))
        return 5;

    /* Clipped composition into a tile offset at (4, 2). */
    uint32_t tile[12 * 12];
    memset(tile, 0, sizeof(tile));
    ciel_font_surface_t surf = {
        .pixels = tile, .stride = 12,
        .tx = 4, .ty = 2, .width = 12, .height = 12,
        .surface_width = 32,
    };
    unsigned adv = ciel_font_draw(&font, &surf, 0, 0, 32, "XX", 0x00abcdefu);
    if (adv != 16)
        return 6;
    /* At (x=7, y=2) -> tile (3, 0): rightmost pixel of first 'X' row 2 (0x81 -> bit 0 set). */
    if (tile[0 * 12 + 3] != 0x00abcdefu || tile[0 * 12 + 2] != 0)
        return 7;
    /* At (x=8, y=2) -> tile (4, 0): leftmost pixel of second 'X' row 2 (0x81 -> bit 7 set). */
    if (tile[0 * 12 + 4] != 0x00abcdefu || tile[0 * 12 + 5] != 0)
        return 8;
    return 0;
}
""")
    subprocess.run([exe], check=True)
    print("Standalone libfont (PSF2, metrics, UTF-8 clusters, clipped composition): OK")
