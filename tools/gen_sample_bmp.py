#!/usr/bin/env python3
"""Draw Lighthouse Point, the viewer's 128 x 96 sample, without image dependencies."""

import random
import struct
import sys
from pathlib import Path

width, height = 128, 96
sky = [0x3969B4, 0x437BC4, 0x5091D4, 0x64A9E2, 0x78C2EE, 0x94D7EF, 0xB1E8F1]
sea = [0x53C6CC, 0x26A7C6, 0x1C8DBB, 0x1D77AD, 0x205A94, 0x213F76]
paper, cream, shade, ink = 0xFFFADE, 0xFFDE9F, 0x99ACC7, 0x202F52
red, dark_red = 0xEB5640, 0xA5353F
rng = random.Random(1896)
canvas = [[sky[y // 9] if y < 58 else sea[(y - 58) // 7]] * width for y in range(height)]


def line(x, y, end, color):
    if 0 <= y < height:
        for i in range(max(0, x), min(width, end + 1)):
            canvas[y][i] = color


def rect(x, y, end, bottom, color):
    for row in range(y, bottom + 1):
        line(x, row, end, color)


def ridge(points, bottom, color):
    for (x, y), (u, v) in zip(points, points[1:]):
        for i in range(x, u):
            rect(i, y + (v - y) * (i - x) // (u - x), i, bottom, color)


# Sunlit eddies above the strait.
for x, y, r in [(110, 17, 6), (101, 21, 4), (121, 19, 7), (4, 28, 10),
                (15, 34, 7), (22, 39, 4), (74, 38, 4), (86, 35, 8),
                (99, 31, 13), (111, 39, 7), (126, 33, 11)]:
    for j in range(-r, 1):
        dx = int((r * r - j * j) ** .5)
        line(x - dx, y + j, x + dx, paper)
        if j > -r + 3:
            line(x - dx + 3, y + j, x + dx, 0xD7E8EF)
    line(x - r - 6, y, x + r + 7, paper)
for x, y in [(3, 12), (61, 43), (115, 45), (82, 16), (50, 33)]:
    line(x, y, x + 12, paper)
    line(x + 6, y - 1, x + 16, paper)
for x, y in [(56, 13), (68, 18), (64, 8)]:
    line(x - 3, y, x - 2, ink)
    line(x - 1, y + 1, x, ink)
    line(x + 1, y, x + 2, ink)
ridge([(55, 58), (76, 51), (83, 53), (98, 48), (108, 52), (122, 47), (128, 49)], 57, 0x729AB8)
ridge([(77, 58), (95, 54), (106, 55), (116, 51), (128, 49)], 57, 0x437398)
line(0, 58, 127, paper)
for _ in range(160):
    x, y = rng.randrange(128), rng.randrange(59, 96)
    line(x, y, x + rng.randrange(1, 8), rng.choice([0x86E4DD, paper, sea[(y - 61) // 7]]))

# A little sloop and its reflection.
for i in range(13):
    line(99 - i // 2, 57 + i, 99, paper)
    if i > 3:
        line(101, 57 + i, 101 + (i - 3) // 2, cream)
rect(100, 56, 100, 70, ink)
line(92, 70, 107, ink)
line(94, 71, 105, dark_red)
line(92, 72, 111, paper)
line(96, 74, 103, shade)
line(98, 76, 102, cream)

# Headland, keeper's cottage and striped tower.
ridge([(0, 48), (28, 56), (51, 55), (67, 61), (71, 70), (82, 75)], 76, ink)
for x, y, w in [(10, 58, 12), (43, 57, 10), (56, 60, 7), (67, 66, 4)]:
    for j in range(76 - y):
        line(x - j // 2, y + j, x + w - j, 0x90535B if j > 4 else 0xC57C5D)
line(57, 76, 87, paper)
ridge([(0, 45), (22, 49), (48, 52), (65, 59)], 60, 0x4C834D)
ridge([(0, 44), (23, 49), (47, 51), (65, 58)], 57, 0xB9BE57)
rect(17, 43, 37, 52, cream)
rect(21, 46, 24, 52, ink)
rect(28, 46, 31, 49, ink)
rect(22, 35, 24, 40, dark_red)
ridge([(14, 44), (20, 38), (34, 38), (40, 44)], 44, dark_red)
rect(17, 42, 34, 43, red)
for j in range(31):
    r = 4 + j // 10
    stripe = 8 <= j < 15 or 22 <= j < 28
    line(40 - r, 23 + j, 40 + r, ink)
    line(41 - r, 23 + j, 40 + r - 1, dark_red if stripe else shade)
    line(41 - r, 23 + j, 41, red if stripe else paper)
for y in [26, 40, 49]:
    rect(38, y, 39, y + 2, ink)
rect(35, 15, 45, 22, ink)
rect(36, 16, 44, 19, 0xFFB941)
rect(37, 16, 40, 18, paper)
rect(42, 16, 42, 19, ink)
rect(33, 20, 47, 20, ink)
rect(33, 22, 47, 23, ink)
rect(40, 8, 40, 11, ink)
ridge([(33, 15), (40, 10), (48, 15)], 15, dark_red)
ridge([(34, 14), (40, 10), (42, 14)], 14, red)

# Foreground pines and wildflowers.
for x, y, size in [(4, 22, 40), (13, 33, 35), (6, 47, 31), (26, 54, 24), (119, 64, 33)]:
    for i in range(size):
        r = i // 4 - i % 6 // 3
        line(x - r, y + i, x + r, 0x173D49)
        line(x - r, y + i, x - r // 2, 0x27705B)
ridge([(0, 54), (21, 63), (49, 70), (72, 84), (95, 91), (128, 78)], 95, 0x183449)
ridge([(0, 58), (20, 66), (45, 73), (83, 93), (96, 95), (128, 82)], 95, 0x286451)
for _ in range(430):
    x, y = rng.randrange(width), rng.randrange(61, 96)
    if canvas[y][x] == 0x286451:
        line(x, y, x + rng.randrange(3), rng.choice([0x589348, 0x99B342, 0x193F46, cream, red]))

stride = (width * 3 + 3) & ~3
pixels = bytearray()
for row in reversed(canvas):
    for color in row:
        pixels.extend(color.to_bytes(3, "little"))
    pixels.extend(bytes(stride - width * 3))

file_header = struct.pack("<2sIHHI", b"BM", 54 + len(pixels), 0, 0, 54)
dib_header = struct.pack("<IiiHHIIiiII", 40, width, height, 1, 24, 0,
                         len(pixels), 2835, 2835, 0, 0)
Path(sys.argv[1]).write_bytes(file_header + dib_header + pixels)
