"""Generate a two-page pocket guide with an original sunset woodcut."""
import random
import sys
import zlib
from pathlib import Path


def coast():
    width, height = 448, 146
    rng = random.Random(37)
    sky = [0x446A92, 0x6691AA, 0x98B5BA, 0xFFD39A, 0xFAAB76, 0xF88454]
    sea = [0x569AA6, 0x4289A1, 0x34788F, 0x226177, 0x174E66]
    art = [[sky[y // 15] if y < 89 else sea[(y - 89) // 12]] * width for y in range(height)]

    def stroke(x, y, w, color):
        for i in range(max(0, x), min(width, x + w)):
            art[y][i] = color

    for y in range(20, 89):
        r = int((35**2 - (y - 55)**2)**.5)
        stroke(294 - r, y, 2*r, 0xFFF4BB)
    for y in range(90, height):
        for _ in range(6):
            stroke(rng.randrange(width), y, rng.randrange(3, 45), 0x94C4BF)
        stroke(270 + rng.randrange(20), y, rng.randrange(16, 56), rng.choice([0xFFE49E, 0xFF9865]))
    for x, y, w in [(45, 23, 79), (135, 45, 56), (352, 38, 80), (229, 64, 59)]:
        for i in range(5):
            stroke(x - i * 6, y + i, w + i * 9, 0xFFE3B8)

    def ridge(points, end, color):
        for (x, y), (u, v) in zip(points, points[1:]):
            for i in range(x, u):
                top = y + (v-y) * (i-x) // (u-x) + rng.randrange(3)
                for row in range(max(0, top), end):
                    art[row][i] = color

    ridge([(0, 54), (66, 62), (102, 47), (110, 49), (152, 32), (174, 46),
           (193, 43), (231, 68), (250, 67), (272, 79), (310, 88)], 89, 0x807292)
    ridge([(0, 52), (90, 73), (132, 59), (173, 74), (187, 72), (250, 91)], 94, 0x465B7E)
    ridge([(321, 87), (379, 62), (391, 66), (433, 39), (448, 50)], 93, 0x465B7E)
    ridge([(0, 44), (86, 73), (123, 90), (152, 94), (193, 104)], 108, 0x214668)
    ridge([(352, 106), (386, 92), (426, 85), (448, 62)], 108, 0x183655)
    for i in range(26):
        stroke(236 - i//2, 83+i, i//2+1, 0xFFF5CF)
        stroke(239, 83+i, i//3, 0xFFD49C)
    for i in range(5):
        stroke(220+i, 110+i, 32-i*2, 0x122E49)
    ridge([(0, 82), (78, 98), (136, 121), (229, 144), (264, 156), (448, 124)], height, 0x122F46)
    for x in list(range(0, 132, 5)) + list(range(366, 448, 6)):
        h = rng.randrange(18, 58) + max(0, 70-x)
        for i in range(h):
            r = max(0, i // 6 - (i % 10) // 3)
            stroke(x-r, height-h+i, 2*r+1, 0x10283F)
    for x, y in [(202, 19), (215, 25), (226, 14)]:
        for i in range(-5, 6):
            stroke(x+i, y-abs(i)//2, 2, 0x122F46)
    return b"".join(pixel.to_bytes(3, "big") for row in art for pixel in row)


def stream(data, fields=""):
    packed = zlib.compress(data, 9)
    head = f"<<{fields} /Length {len(packed)} /Filter /FlateDecode>>\nstream\n"
    return head.encode() + packed + b"\nendstream"


navy, pine, rust = "0.06 0.18 0.29", "0.03 0.39 0.42", "0.73 0.26 0.12"


def text(x, y, size, value, color=navy, face="R"):
    return f"{color} rg BT /{face} {size} Tf {x} {688-y} Td ({value}) Tj ET\n"


def page(n, title, body):
    s = text(36, 32, 11, "FIELD NOTES   /   THE PACIFIC", pine, "B")
    s += text(383, 32, 11, f"NO.  0{n}    /    02", rust, "B")
    s += f"{pine} rg 36 645 448 2 re f\n"
    s += text(35, 84, 34, title, navy, "B")
    s += body
    s += f"{pine} rg 36 46 448 1 re f\n"
    s += text(36, 663, 11, "CIEL   /   POCKET GUIDES", pine, "B")
    s += text(469, 663, 11, f"0{n}", rust, "B")
    return stream(s.encode())


first = text(36, 110, 15, "A slow journey along the edge of the sea.", pine, "I")
first += "q 448 0 0 146 36 414 cm /Coast Do Q\n"
first += text(36, 293, 11, "Fig. 1    The last boat crossing the sound at dusk.", pine, "I")
first += text(36, 336, 20, "Between the tides", navy, "B")
first += text(36, 364, 14, "Every evening, a little red boat leaves the old wooden pier.")
first += text(36, 384, 14, "From the headland you can follow its wake across the water,")
first += text(36, 404, 14, "a ribbon of gold that disappears before the sun does.")
first += text(36, 455, 20, "The coastal path", navy, "B")
first += text(36, 483, 14, "Walk north through the cedars until you hear the bell buoy.")
first += text(36, 503, 14, "A flight of stone steps leads down to a sheltered beach.")
first += text(36, 551, 12, "ON THE NEXT PAGE", rust, "B")
first += text(36, 578, 16, "Three stops on the morning walk", pine, "I")
second = text(36, 112, 15, "Three stops before the tide turns.", pine, "I")
for i, (title, a, b) in enumerate([
        ("The old pier", "The fishing boats come in at first light. On a quiet day,", "seals follow them all the way to the harbor steps."),
        ("Cedar grove", "A cool path winds between the trunks. Look for small", "clusters of orange mushrooms after a night of rain."),
        ("The lighthouse", "At the top of the bluff, the horizon opens on both sides.", "Stay until the keeper switches off the lamp.")]):
    y = 176 + i * 145
    second += text(36, y, 21, f"0{i+1}", rust, "B") + text(86, y, 21, title, navy, "B")
    second += text(86, y+32, 14, a) + text(86, y+53, 14, b)

objects = [b"<</Type/Catalog/Pages 2 0 R>>", b"<</Type/Pages/Kids[3 0 R 4 0 R]/Count 2"
           b"/MediaBox[0 0 520 688]/Resources<</Font<</R 7 0 R/B 8 0 R/I 9 0 R>>/XObject<</Coast 10 0 R>>>>>>",
           b"<</Type/Page/Parent 2 0 R/Contents 5 0 R>>", b"<</Type/Page/Parent 2 0 R/Contents 6 0 R>>",
           page(1, "The North Coast", first), page(2, "A morning walk", second)]
for font in ("Helvetica", "Helvetica-Bold", "Helvetica-Oblique"):
    objects.append(f"<</Type/Font/Subtype/Type1/BaseFont/{font}>>".encode())
objects.append(stream(coast(), "/Type/XObject/Subtype/Image/Width 448/Height 146/ColorSpace/DeviceRGB/BitsPerComponent 8"))
pdf = bytearray(b"%PDF-1.4\n%\xe2\xe3\xcf\xd3\n")
refs = ["0000000000 65535 f \n"]
for i, obj in enumerate(objects, 1):
    refs.append(f"{len(pdf):010d} 00000 n \n")
    pdf.extend(f"{i} 0 obj\n".encode() + obj + b"\nendobj\n")
start = len(pdf)
pdf.extend((f"xref\n0 {len(refs)}\n" + "".join(refs) +
            f"trailer\n<</Size {len(refs)}/Root 1 0 R>>\nstartxref\n{start}\n%%EOF\n").encode())
Path(sys.argv[1]).write_bytes(pdf)
