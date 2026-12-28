"""Exercise the Brush model and compare exported pixels to an independent decoder."""
import io
from pathlib import Path
import subprocess
import tempfile

from PIL import Image


with tempfile.TemporaryDirectory() as tmp:
    test = Path(tmp) / "brush"
    subprocess.run([
        "cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-O1",
        "-Iapps/brush", "-Ilibraries/libdeflate/include", "apps/brush/paint.c",
        "apps/brush/export.c", "libraries/libdeflate/deflate.c", "-x", "c", "-",
        "-Wl,--wrap=malloc", "-o", test
    ], check=True, input=b"""
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "export.h"

static int fail;
void *__real_malloc(size_t n);
void *__wrap_malloc(size_t n) { return fail ? NULL : __real_malloc(n); }

static int emit(void *ctx, const void *buf, unsigned n)
{
    return !ctx || fwrite(buf, 1, n, ctx) != n;
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    document_t d = {.image = image_create(33, 19)};
    uint32_t *v = d.image.pixels;
    const pen_t brush = {BRUSH, ROUND, 5, 0x8080ff40, false};
    assert(begin_edit(&d));
    stroke(&d, brush, 0, 0, 32, 18);
    stroke(&d, brush, 32, 18, 0, 0);
    assert(commit_edit(&d) && v[9*33+16] == brush.color && v[0] == brush.color);
    assert(v[32] == 0 && v[19*33-1] == brush.color);
    d.saved = d.revision;
    assert(begin_edit(&d));
    pixel(&d, 0, 0, 0x00abcdef);
    assert(commit_edit(&d) && !v[0]);
    history(&d, false);
    assert(d.revision == d.saved && v[0] == brush.color);
    history(&d, true);
    assert(v[0] == 0);
    history(&d, false);
    assert(begin_edit(&d));
    pixel(&d, 0, 0, 0xffffffff);
    fail = 1;
    pixel(&d, 32, 18, 0xffffffff);
    fail = 0;
    assert(!commit_edit(&d) && v[0] == brush.color && d.redo);
    assert(begin_edit(&d));
    clear_area(&d, (rect_t){0,0,33,19});
    assert(commit_edit(&d) && !d.redo);
    assert(begin_edit(&d));
    shape(&d, (pen_t){RECTANGLE, ROUND, 1, 0xff112233, false}, 30, 17, 3, 2);
    assert(commit_edit(&d) && begin_edit(&d));
    flood(&d, 5, 9, 0x80996633);
    assert(commit_edit(&d) && !v[0] && v[99+4] == 0x80996633 && v[99+3] == 0xff112233);
    assert(begin_edit(&d));
    image_t copy = extract(d.image, (rect_t){3,3,2,2});
    paste(&d, copy, -1, 0);
    free(copy.pixels);
    assert(commit_edit(&d) && v[0] == 0x80996633 && v[1] == 0);
    assert(resize_image(&d, (rect_t){3,3,4,5}) && d.image.pixels[0] == 0xff112233);
    history(&d, false);
    history(&d, false);
    assert(d.image.w == 33 && !d.image.pixels[0]);
    history(&d, true);
    history(&d, true);
    assert(d.image.h == 5 && d.image.pixels[1] == 0x80996633);
    replace_image(&d, image_create(513, 193));
    for (unsigned i = 0; i < 513*193; i++)
        d.image.pixels[i] = i < 8200 ? 0x5500ff00 : i * 3187301u;
    enum format fmt = atoi(argv[1]);
    assert(encode(d.image, fmt, emit, NULL) != 0);
    assert(!encode(d.image, fmt, emit, stdout));
    replace_image(&d, (image_t){0});
    return 0;
}
""")
    raw = b"".join((0x5500ff00 if i < 8200 else (i * 3187301) & 0xffffffff).to_bytes(4, "little")
                   for i in range(513 * 193))
    expected = Image.frombytes("RGBA", (513, 193), raw, "raw", "BGRA")
    for fmt, name in enumerate(("PNG", "WEBP", "BMP")):
        data = subprocess.check_output([test, str(fmt)])
        actual = Image.open(io.BytesIO(data))
        assert actual.size == expected.size and actual.format == name
        if name == "BMP":
            white = Image.new("RGBA", expected.size, "white")
            expected = Image.alpha_composite(white, expected).convert("RGB")
        assert actual.tobytes() == expected.tobytes(), name
print("Brush: strokes, alpha, fill, crop, history, failed edits and PNG/WebP/BMP pixels: OK")
