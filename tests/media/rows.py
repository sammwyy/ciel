"""Generate a multi-IDAT RGBA image with all five PNG filters."""
from pathlib import Path
import struct
import sys
import zlib


def chunk(tag, data):
    return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data))


def paeth(a, b, c):
    base = a + b - c
    return min((a, b, c), key=lambda v: abs(base - v))


w, h = 1024, 512
header = struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)
png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header)
raw = bytearray()
prev = bytes(w * 4)
for y in range(h):
    row = b"".join(bytes([x, y % 256, x // 8, 255 - y // 2]) for x in range(64)) * (w // 64)
    mode = y % 5
    raw.append(mode)
    for i, v in enumerate(row):
        a = row[i-4] if i >= 4 else 0
        b = prev[i]
        c = prev[i-4] if i >= 4 else 0
        prediction = paeth(a, b, c) if mode == 4 else (0, a, b, (a+b)//2)[mode]
        raw.append((v - prediction) & 255)
    prev = row
packed = zlib.compress(raw)
png += b"".join(chunk(b"IDAT", packed[i:i+701]) for i in range(0, len(packed), 701))
Path(sys.argv[1]).write_bytes(png + chunk(b"IEND", b""))
