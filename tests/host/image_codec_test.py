"""Cross-check standalone libpng and libjpeg against Pillow and damaged inputs."""
import io
from pathlib import Path
import struct
import subprocess
import tempfile
import zlib

from PIL import Image


def make_png(w, h, ct, rows_bytes, plte=None, trns=None):
    def chunk(tag, data):
        crc = zlib.crc32(tag + data) & 0xffffffff
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", crc)

    out = bytearray(b"\x89PNG\r\n\x1a\n")
    out += chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, ct, 0, 0, 0))
    if plte is not None:
        out += chunk(b"PLTE", plte)
    if trns is not None:
        out += chunk(b"tRNS", trns)
    out += chunk(b"IDAT", zlib.compress(rows_bytes))
    out += chunk(b"IEND", b"")
    return bytes(out)


with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "imgtest"
    subprocess.run([
        "cc", "-Wall", "-Werror", "-Os",
        "-Ilibraries/libpng/include", "-Ilibraries/libjpeg/include",
        "-Ilibraries/libdeflate/include",
        "libraries/libdeflate/deflate.c",
        "libraries/libpng/png.c",
        "libraries/libjpeg/jpeg.c",
        "third_party/tjpgd/tjpgd.c",
        "-x", "c", "-", "-o", exe,
    ], check=True, input=b"""
#include <jpeg.h>
#include <png.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct { const unsigned char *p; unsigned n, pos; } mem_t;
static int mem_read(void *ctx, void *dst, unsigned count) {
    mem_t *m = ctx;
    if (count > 23) count = 23;
    if (count > m->n - m->pos) count = m->n - m->pos;
    for (unsigned i = 0; i < count; i++) ((unsigned char *)dst)[i] = m->p[m->pos++];
    return count;
}

int main(int argc, char **argv) {
    FILE *fp = fopen(argv[2], "rb");
    if (!fp) return 2;
    fseek(fp, 0, SEEK_END);
    long len = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    unsigned char *raw = malloc(len ? len : 1);
    if (len && fread(raw, 1, len, fp) != (size_t)len) return 2;
    fclose(fp);
    mem_t m = {raw, (unsigned)len, 0};
    unsigned max_w = argc > 3 ? (unsigned)atoi(argv[3]) : 0;
    unsigned max_h = argc > 4 ? (unsigned)atoi(argv[4]) : 0;
    unsigned cap = argc > 5 ? (unsigned)atoi(argv[5]) : 65536;
    uint32_t *pix = calloc(cap ? cap : 1, 4);
    unsigned w = 0, h = 0;
    int rc;
    if (argv[1][0] == 'p')
        rc = max_w ? ciel_png_fit(mem_read, &m, pix, cap, max_w, max_h, &w, &h, 1<<20)
                   : ciel_png_decode(mem_read, &m, pix, cap, &w, &h);
    else if (argv[1][0] == 'j')
        rc = max_w ? ciel_jpeg_fit(mem_read, &m, pix, cap, max_w, max_h, &w, &h, 1<<20)
                   : ciel_jpeg_decode(mem_read, &m, pix, cap, &w, &h);
    else
        rc = ciel_jpeg_probe(mem_read, &m, &w, &h, 1<<20);
    if (rc) return 1;
    printf("%u %u\\n", w, h);
    if (argv[1][0] != 'r')
        fwrite(pix, 4, w * h, stdout);
    return 0;
}
""")

    def run_dec(mode, data, *extra, ok=True):
        p = Path(tmp) / "in.bin"
        p.write_bytes(data)
        res = subprocess.run([exe, mode, p, *map(str, extra)], stdout=subprocess.PIPE)
        assert res.returncode == (0 if ok else 1), (mode, extra, res.returncode)
        if not ok:
            return None
        header, _, body = res.stdout.partition(b"\n")
        w, h = map(int, header.split())
        if mode == "r":
            return w, h
        assert len(body) == w * h * 4
        return w, h, struct.unpack(f"<{w * h}I", body)

    # 1. Grayscale (ct=0) with tRNS
    gray = make_png(2, 2, 0, b"\x00\x10\x20\x01\x30\x10", trns=b"\x00\x20")
    w, h, px = run_dec("p", gray)
    assert (w, h) == (2, 2)
    assert px == (0xff101010, 0x00202020, 0xff303030, 0xff404040), [hex(x) for x in px]

    # 2. RGB (ct=2) with tRNS
    rgb = make_png(2, 1, 2, b"\x00\x01\x02\x03\x04\x05\x06", trns=b"\x00\x04\x00\x05\x00\x06")
    w, h, px = run_dec("p", rgb)
    assert (w, h) == (2, 1) and px == (0xff010203, 0x00040506)

    # 3. Indexed PLTE (ct=3) with partial tRNS
    pal = make_png(3, 1, 3, b"\x00\x00\x01\x02",
                   plte=b"\xaa\xbb\xcc\x11\x22\x33\x44\x55\x66",
                   trns=b"\x80")
    w, h, px = run_dec("p", pal)
    assert (w, h) == (3, 1) and px == (0x80aabbcc, 0xff112233, 0xff445566)

    # 4. Gray+Alpha (ct=4)
    ga = make_png(2, 1, 4, b"\x00\x50\x7f\xa0\xff")
    w, h, px = run_dec("p", ga)
    assert (w, h) == (2, 1) and px == (0x7f505050, 0xffa0a0a0)

    # 5. RGBA (ct=6) with fit downscaling and exact-capacity rejection
    im = Image.new("RGBA", (32, 16))
    for y in range(16):
        for x in range(32):
            im.putpixel((x, y), (x * 7, y * 15, (x + y) * 3, 200))
    buf = io.BytesIO()
    im.save(buf, "PNG")
    rgba_png = buf.getvalue()
    w, h, px = run_dec("p", rgba_png)
    assert (w, h) == (32, 16) and px[0] == 0xc8000000
    w, h, px = run_dec("p", rgba_png, 16, 16, 256)
    assert (w, h) == (16, 8)
    run_dec("p", rgba_png, 0, 0, 100, ok=False)  # exact decode must reject undersized buffer

    # Corrupt PNG CRC and missing PLTE
    bad = bytearray(rgba_png)
    bad[-5] ^= 1
    run_dec("p", bytes(bad), ok=False)
    run_dec("p", make_png(1, 1, 3, b"\x00\x00"), ok=False)

    # 6. Baseline JPEG probe, exact decode and scaled fit
    jpg_im = Image.new("RGB", (64, 48), (0x20, 0x80, 0xe0))
    jbuf = io.BytesIO()
    jpg_im.save(jbuf, "JPEG", quality=95, subsampling=0)
    jpg_raw = jbuf.getvalue()
    assert run_dec("r", jpg_raw) == (64, 48)
    w, h, px = run_dec("j", jpg_raw)
    assert (w, h) == (64, 48)
    r = (px[0] >> 16) & 255
    g = (px[0] >> 8) & 255
    b = px[0] & 255
    assert abs(r - 0x20) <= 4 and abs(g - 0x80) <= 4 and abs(b - 0xe0) <= 4
    w, h, px = run_dec("j", jpg_raw, 16, 16, 256)
    assert (w, h) == (16, 12)
    run_dec("j", jpg_raw, 0, 0, 100, ok=False)
    run_dec("j", jpg_raw[:20], ok=False)
    print("Standalone libpng (0/2/3/4/6 + tRNS) and libjpeg (probe/decode/fit): OK")
