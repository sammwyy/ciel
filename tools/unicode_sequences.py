"""Emit canonical mappings and extended grapheme properties from one UCD."""
import sys
from pathlib import Path

from unicode_tables import codepoints


def ranges(name, values):
    print(f"static const uint32_t {name}[] = {{")
    for cp, value in enumerate(values):
        if not cp or value != values[cp - 1]:
            print(f"    0x{(cp << 8) | value:08x}u,")
    print("};")


def generate(root):
    exclude = set()
    for first, last, prop in codepoints(root / "DerivedNormalizationProps.txt"):
        if prop == "Full_Composition_Exclusion":
            exclude.update(range(first, last + 1))
    classes = bytearray(0x110000)
    mappings, pairs = [], []
    for line in (root / "UnicodeData.txt").read_text().splitlines():
        fields = line.split(";")
        cp = int(fields[0], 16)
        classes[cp] = int(fields[3])
        if not fields[5] or fields[5].startswith("<"):
            continue
        values = [int(x, 16) for x in fields[5].split()]
        if len(values) == 2 and cp not in exclude:
            pairs.append((*values, len(mappings)))
        mappings.append((cp, values[0], values[1] if len(values) == 2 else 0))
    ranges("classes", classes)
    print("static const decomposition_t decompositions[] = {")
    for cp, a, b in mappings:
        print(f"    {{{cp}, {a}, {b}}},")
    print("};\nstatic const uint16_t compositions[] = {")
    for _, _, index in sorted(pairs):
        print(f"    {index},")
    print("};")

    graphemes(root)


def graphemes(root):
    names = ["Other", "CR", "LF", "Control", "Extend", "ZWJ", "Regional_Indicator",
             "Prepend", "SpacingMark", "L", "V", "T", "LV", "LVT"]
    props = bytearray(0x110000)
    for first, last, name in codepoints(root / "auxiliary/GraphemeBreakProperty.txt"):
        if name not in ("LV", "LVT"):  # Hangul syllables use arithmetic.
            props[first:last+1] = bytes([names.index(name)]) * (last - first + 1)
    bits = {"Extended_Pictographic": 16, "InCB; Consonant": 32,
            "InCB; Extend": 64, "InCB; Linker": 128}
    for path in ("emoji/emoji-data.txt", "DerivedCoreProperties.txt"):
        for first, last, name in codepoints(root / path):
            if name in bits:
                for cp in range(first, last + 1):
                    props[cp] |= bits[name]
    ranges("clusters", props)


if __name__ == "__main__":
    (graphemes if "--breaks" in sys.argv else generate)(Path(sys.argv[1]))
