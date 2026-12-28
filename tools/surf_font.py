#!/usr/bin/env python3
"""Build the browser's 4-bit Latin, monospace and kana glyph atlas."""
import argparse
import math
from pathlib import Path
import struct

from PIL import Image, ImageDraw, ImageFont


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("fonts", type=Path, help="Liberation Sans TTF directory")
    parser.add_argument("mono", type=Path, help="LiberationMono-Regular.ttf")
    parser.add_argument("cjk", type=Path, help="NotoSansCJK-VF.ttc")
    args = parser.parse_args()
    # Offsets let the renderer touch just the glyphs in a visible run.
    offsets = []
    pixels = bytearray()
    alphabet = "".join(chr(i) for i in range(32, 256)) + "\u2013\u2014\u2018\u2019\u201c\u201d\u2022\u2026\u20ac"
    faces = [(size, weight) for size in (11, 12, 13, 14, 16, 18) for weight in ("Regular", "Bold")]
    symbols = "\u25b7\u25c6\u25cf\u2605\u2606\u2665\u2190\u2191\u2192\u2193\u25a0\u25cb"
    kana = "".join(chr(i) for i in range(0x3000, 0x3100)) + symbols
    runs = [(args.fonts / f"LiberationSans-{weight}.ttf", size, alphabet)
            for size, weight in faces + [(28, "Bold")]]
    runs.extend((args.mono, size, alphabet[:95]) for size in range(10, 15))
    runs.append((args.cjk, 18, kana))
    runs.append((args.fonts / "LiberationSans-Regular.ttf", 44, "ABCDEFGHIJKLMNOPQRSTUVWXYZ"))
    runs.append((args.fonts / "LiberationSans-Regular.ttf", 32, alphabet[:95]))
    for path, size, chars in runs:
        face = ImageFont.truetype(path, size)
        if path == args.cjk:
            face.set_variation_by_axes([400])
        for ch in chars:
            advance = face.getlength(ch)
            w = max(2, math.ceil(advance))
            im = Image.new("L", (w, size))
            baseline = 15 if path == args.cjk else round(size * .79)
            ImageDraw.Draw(im).text((0, baseline), ch, fill=255, font=face, anchor="ls")
            offsets.append(len(pixels))
            pixels.extend(struct.pack("<BH", w, round(advance * 64)))
            data = im.tobytes()
            if len(data) % 2:
                data += b"\0"
            for i in range(0, len(data), 2):
                pixels.append((data[i] & 240) | (data[i+1] >> 4))
    asset = Path(__file__).resolve().parents[1] / "apps/surftable/reader.bin"
    asset.write_bytes(struct.pack(f"<{len(offsets)}I", *offsets) + pixels)


if __name__ == "__main__":
    main()
