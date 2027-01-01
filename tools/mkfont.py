#!/usr/bin/env python3
"""Generate resources/font8x16.c - the 1-bit fallback and 4-bit anti-aliased
fonts used by Ciel (proportional UI regular/bold and 8x16 monospace).

The glyphs are rasterised once on the host from TTF outlines and checked into
the tree, so the kernel build itself has no font dependency.

    tools/mkfont.py [--preview out.png]
"""

import argparse
import os
import sys

from PIL import Image, ImageDraw, ImageFont

# 1-bit fallback candidates (VGA text mode, Win32 raster, PSF2 fallback).
FONT_CANDIDATES = [
    "/usr/share/fonts/liberation-mono-fonts/LiberationMono-Bold.ttf",
    "/usr/share/fonts/liberation-mono/LiberationMono-Bold.ttf",
    "/usr/share/fonts/dejavu-sans-mono-fonts/DejaVuSansMono-Bold.ttf",
    "/usr/share/fonts/liberation-mono-fonts/LiberationMono-Regular.ttf",
    "/usr/share/fonts/liberation-mono/LiberationMono-Regular.ttf",
    "/usr/share/fonts/adobe-source-code-pro-fonts/SourceCodePro-Regular.otf",
    "/usr/share/fonts/dejavu-sans-mono-fonts/DejaVuSansMono.ttf",
]

UI_REGULAR_CANDIDATES = [
    "/usr/share/fonts/google-noto/NotoSans-Regular.ttf",
    "/usr/share/fonts/google-droid-sans-fonts/DroidSans.ttf",
    "/usr/share/fonts/liberation-sans-fonts/LiberationSans-Regular.ttf",
    "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
]

UI_BOLD_CANDIDATES = [
    "/usr/share/fonts/google-noto/NotoSans-SemiBold.ttf",
    "/usr/share/fonts/google-noto/NotoSans-Bold.ttf",
    "/usr/share/fonts/google-droid-sans-fonts/DroidSans-Bold.ttf",
    "/usr/share/fonts/liberation-sans-fonts/LiberationSans-Bold.ttf",
    "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans-Bold.ttf",
]

MONO_AA_CANDIDATES = [
    "/usr/share/fonts/google-noto/NotoSansMono-Regular.ttf",
    "/usr/share/fonts/adwaita-mono-fonts/AdwaitaMono-Regular.ttf",
    "/usr/share/fonts/liberation-mono-fonts/LiberationMono-Regular.ttf",
    "/usr/share/fonts/dejavu-sans-mono-fonts/DejaVuSansMono.ttf",
]

CELL_W, CELL_H = 8, 16
FIRST, LAST = 0x20, 0x7E
# Latin-1 Supplement: accented Western European letters and punctuation.
# 0x80-0x9F (C1 controls) stay blank, same as the other unprintable codes.
EXT_FIRST, EXT_LAST = 0xA0, 0xFF
SIZE = 15
BASELINE = 13          # pixel row of the baseline inside the 16px cell
X_OFFSET = 0
THRESHOLD = 110

AA_SIZE = 13
AA_BASELINE = 12
AA_ALPHA_GAMMA = 0.88

# Hand-drawn glyphs for the box-drawing/symbol codes Ciel uses internally
# (window decorations, list markers).  Index -> 16 rows of 8 bits.
EXTRA = {
    0x10: [  # right-pointing triangle (menu submenu / prompt marker)
        0, 0, 0, 0x20, 0x30, 0x38, 0x3C, 0x3E,
        0x3E, 0x3C, 0x38, 0x30, 0x20, 0, 0, 0],
    0x11: [  # down-pointing triangle
        0, 0, 0, 0, 0, 0, 0xFE, 0x7C,
        0x7C, 0x38, 0x38, 0x10, 0, 0, 0, 0],
    0x12: [  # up-pointing triangle
        0, 0, 0, 0x10, 0x38, 0x38, 0x7C, 0x7C,
        0xFE, 0, 0, 0, 0, 0, 0, 0],
    0x13: [  # bullet
        0, 0, 0, 0, 0, 0x18, 0x3C, 0x3C,
        0x3C, 0x18, 0, 0, 0, 0, 0, 0],
    0x14: [  # check mark
        0, 0, 0, 0x02, 0x06, 0x0C, 0x98, 0xD8,
        0x70, 0x30, 0x20, 0, 0, 0, 0, 0],
    0x15: [  # horizontal ellipsis
        0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0xDB, 0xDB, 0, 0, 0],
}


def find_font(candidates=FONT_CANDIDATES, label="monospace"):
    for path in candidates:
        if os.path.exists(path):
            return path
    raise SystemExit("no suitable %s TTF found" % label)


def render(path):
    font = ImageFont.truetype(path, SIZE)
    glyphs = {}
    for code in list(range(FIRST, LAST + 1)) + list(range(EXT_FIRST, EXT_LAST + 1)):
        img = Image.new("L", (CELL_W, CELL_H), 0)
        draw = ImageDraw.Draw(img)
        draw.fontmode = "1"  # no antialiasing: crisp 1-bit output
        draw.text((X_OFFSET, BASELINE), chr(code), font=font, fill=255,
                  anchor="ls")
        rows = []
        px = img.load()
        for y in range(CELL_H):
            bits = 0
            for x in range(CELL_W):
                if px[x, y] >= THRESHOLD:
                    bits |= 0x80 >> x
            rows.append(bits)
        glyphs[code] = rows
    glyphs.update(EXTRA)
    return glyphs


def quant4(value, gamma=AA_ALPHA_GAMMA):
    if value <= 0:
        return 0
    if value >= 255:
        return 15
    q = round(((value / 255.0) ** gamma) * 15.0)
    return max(0, min(15, q))


def render_aa_extra(mono):
    """Render supersampled 4-bit anti-aliased UI symbols for codes 0x10-0x15."""
    scale = 4
    w, h = 8, CELL_H
    shapes = {}

    def make(draw_fn, adv):
        hi = Image.new("L", (w * scale, h * scale), 0)
        draw_fn(ImageDraw.Draw(hi), scale)
        lo = hi.resize((w, h), Image.Resampling.BOX)
        return lo, 8 if mono else adv

    # 0x10: right-pointing triangle
    shapes[0x10] = make(lambda d, s: d.polygon(
        [(2*s, 4*s), (6*s, 8*s), (2*s, 12*s)], fill=255), 8)
    # 0x11: down-pointing triangle
    shapes[0x11] = make(lambda d, s: d.polygon(
        [(1*s, 6*s), (7*s, 6*s), (4*s, 11*s)], fill=255), 8)
    # 0x12: up-pointing triangle
    shapes[0x12] = make(lambda d, s: d.polygon(
        [(1*s, 10*s), (7*s, 10*s), (4*s, 5*s)], fill=255), 8)
    # 0x13: bullet
    shapes[0x13] = make(lambda d, s: d.ellipse(
        [2*s, 6*s, 6*s, 10*s], fill=255), 7)
    # 0x14: check mark
    shapes[0x14] = make(lambda d, s: d.line(
        [(1*s + 2, 8*s), (3*s + 1, 11*s), (7*s - 1, 4*s + 2)],
        fill=255, width=s + 1, joint="curve"), 8)
    # 0x15: horizontal ellipsis
    def draw_dots(d, s):
        for cx in (1.5, 4.0, 6.5):
            d.ellipse([cx*s - s*0.65, 11*s - s*0.65, cx*s + s*0.65, 11*s + s*0.65], fill=255)
    shapes[0x15] = make(draw_dots, 8)
    return shapes


def pack_tight(img, advance, pad_left, mono, gamma=AA_ALPHA_GAMMA):
    w, h = img.size
    px = img.load()
    grid = [[quant4(px[x, y], gamma) for x in range(w)] for y in range(h)]
    min_x, max_x = w, -1
    min_y, max_y = h, -1
    for y in range(h):
        for x in range(w):
            if grid[y][x]:
                if x < min_x: min_x = x
                if x > max_x: max_x = x
                if y < min_y: min_y = y
                if y > max_y: max_y = y
    if max_x < min_x:
        return (advance, 0, 0, 0, 0, b"")
    bw = max_x - min_x + 1
    bh = max_y - min_y + 1
    xoff = min_x - pad_left
    if mono:
        if xoff < 0:
            xoff = 0
        if xoff + bw > CELL_W:
            bw = CELL_W - xoff
    yoff = min_y
    nibbles = []
    for y in range(yoff, yoff + bh):
        for x in range(min_x, min_x + bw):
            nibbles.append(grid[y][x])
    if len(nibbles) & 1:
        nibbles.append(0)
    packed = bytes((nibbles[i] << 4) | nibbles[i + 1] for i in range(0, len(nibbles), 2))
    return (advance, xoff, yoff, bw, bh, packed)


def render_aa(path, size, baseline, mono):
    font = ImageFont.truetype(path, size)
    extra = render_aa_extra(mono)
    entries = []
    blob = bytearray()
    codes = set(range(FIRST, LAST + 1)) | set(range(EXT_FIRST, EXT_LAST + 1))
    pad_left = 0 if mono else 2
    canvas_w = CELL_W if mono else 20
    for code in range(256):
        if code in extra:
            img, adv = extra[code]
            adv, xoff, yoff, bw, bh, data = pack_tight(img, adv, 0, mono, gamma=1.0)
        elif code in codes:
            ch = chr(code)
            adv = CELL_W if mono else max(1, round(font.getlength(ch)))
            img = Image.new("L", (canvas_w, CELL_H), 0)
            draw = ImageDraw.Draw(img)
            ox = round((CELL_W - font.getlength(ch)) / 2) if mono else pad_left
            bb = font.getbbox(ch, anchor="ls")
            by = baseline
            if bb and by + bb[1] < 0:
                by = -bb[1]
            if bb and by + bb[3] > CELL_H:
                by = max(by - (by + bb[3] - CELL_H), -bb[1] if bb else 0)
            draw.text((ox, by), ch, font=font, fill=255, anchor="ls")
            adv, xoff, yoff, bw, bh, data = pack_tight(img, adv, pad_left, mono)
        else:
            adv, xoff, yoff, bw, bh, data = (CELL_W if mono else 0, 0, 0, 0, 0, b"")
        off = len(blob)
        blob.extend(data)
        entries.append((adv, xoff, yoff, bw, bh, off))
    return entries, bytes(blob)


def preview(glyphs, out):
    cols = 32
    rows = (0x100 + cols - 1) // cols
    img = Image.new("L", (cols * CELL_W, rows * CELL_H), 0)
    px = img.load()
    for code, bitmap in glyphs.items():
        cx, cy = (code % cols) * CELL_W, (code // cols) * CELL_H
        for y, bits in enumerate(bitmap):
            for x in range(CELL_W):
                if bits & (0x80 >> x):
                    px[cx + x, cy + y] = 255
    img.resize((img.width * 3, img.height * 3), Image.NEAREST).save(out)


def emit_aa_face(f, name, entries, blob, mono):
    f.write("static const font_aa_glyph_t %s_glyphs[256] = {\n" % name)
    for code, (adv, xoff, yoff, bw, bh, off) in enumerate(entries):
        f.write("    { %u, %d, %u, %u, %u, 0, %u },\n" % (adv, xoff, yoff, bw, bh, off))
    f.write("};\n\n")
    f.write("static const uint8_t %s_pixels[%u] = {\n" % (name, len(blob)))
    for i in range(0, len(blob), 16):
        chunk = blob[i:i + 16]
        f.write("    " + ", ".join("0x%02X" % b for b in chunk) + ",\n")
    f.write("};\n\n")
    f.write("const font_aa_face_t %s = {\n" % name)
    f.write("    %s_glyphs, %s_pixels, %u, %u\n" % (name, name, CELL_H, 1 if mono else 0))
    f.write("};\n\n")


def emit(glyphs, faces, path, source):
    with open(path, "w") as f:
        f.write("/* 8x16 fallback bitmap and 4-bit anti-aliased fonts for Ciel.\n"
                " *\n"
                " * Generated by tools/mkfont.py from %s;\n"
                " * codes 0x10-0x15 are UI symbols. 0x20-0x7E is ASCII,\n"
                " * 0xA0-0xFF is the Latin-1 Supplement (0x80-0x9F are blank).\n"
                " */\n\n" % source)
        f.write("#include \"font_aa.h\"\n\n")
        f.write("const uint8_t font8x16[256][16] = {\n")
        for code in range(256):
            bitmap = glyphs.get(code, [0] * 16)
            ch = chr(code) if 0x20 <= code < 0x7F else "."
            if ch in ("\\", "*", "/"):
                ch = "?"
            f.write("    /* 0x%02X %s */ { " % (code, ch))
            f.write(", ".join("0x%02X" % b for b in bitmap))
            f.write(" },\n")
        f.write("};\n\n")
        for name, entries, blob, mono in faces:
            emit_aa_face(f, name, entries, blob, mono)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--preview")
    ap.add_argument("--out", default="resources/font8x16.c")
    args = ap.parse_args()

    source = find_font(FONT_CANDIDATES, "fallback monospace")
    ui_reg = find_font(UI_REGULAR_CANDIDATES, "UI regular")
    ui_bold = find_font(UI_BOLD_CANDIDATES, "UI bold")
    mono_aa = find_font(MONO_AA_CANDIDATES, "AA monospace")

    glyphs = render(source)
    faces = [
        ("font_aa_ui", *render_aa(ui_reg, AA_SIZE, AA_BASELINE, False), False),
        ("font_aa_ui_bold", *render_aa(ui_bold, AA_SIZE, AA_BASELINE, False), False),
        ("font_aa_mono", *render_aa(mono_aa, AA_SIZE, AA_BASELINE, True), True),
    ]
    names = ", ".join(os.path.basename(p) for p in (source, ui_reg, ui_bold, mono_aa))
    emit(glyphs, faces, args.out, names)
    if args.preview:
        preview(glyphs, args.preview)
    sizes = ", ".join("%s=%uB" % (n, len(b) + 256 * 8) for n, _, b, _ in faces)
    print("wrote %s (%s)" % (args.out, sizes), file=sys.stderr)


if __name__ == "__main__":
    main()
