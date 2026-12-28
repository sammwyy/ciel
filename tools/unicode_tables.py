"""Generate the optional i586 tables from a local Unicode Character Database."""
import sys
from pathlib import Path


def codepoints(path):
    for line in path.read_text().splitlines():
        entry = line.split("#", 1)[0].strip()
        if entry:
            span, value = map(str.strip, entry.split(";", 1))
            ends = span.split("..")
            yield int(ends[0], 16), int(ends[-1], 16), value


def emit_case(name, entries):
    # Consecutive pairs of alternating capitals and lowercase letters are
    # common. A stride of two encodes the whole run with one delta.
    runs = []
    for cp, delta in entries:
        if runs:
            start, end, step, previous = runs[-1]
            if delta == previous and (cp - end == step or (start == end and cp == end + 2)):
                runs[-1] = start, cp, cp - end, delta
                continue
        runs.append((cp, cp, 1, delta))
    print(f"static const mapping_t {name}[] = {{")
    for start, end, step, delta in runs:
        print(f"    {{{start}, {end - start}, {step}, {delta}}},")
    print("};")


def generate(root):
    size = 0x110000
    properties = [0] * size
    lower, upper = [], []
    for line in (root / "UnicodeData.txt").read_text().splitlines():
        fields = line.split(";")
        cp, label, category = int(fields[0], 16), fields[1], fields[2]
        if label.endswith(", First>"):
            first = cp
            continue
        start = first if label.endswith(", Last>") else cp
        flags = (1 if category.startswith("L") else 0) | (2 if category == "Nd" else 0)
        if category == "Ll":
            flags |= 4
        if category == "Lu":
            flags |= 8
        if category == "Cc":
            flags |= 16
        if category in ("Mn", "Me", "Cf"):
            flags |= 32
        if category[0] in "LMNPS" or category == "Zs":
            flags |= 64
        properties[start:cp + 1] = [flags] * (cp - start + 1)
        for index, table in ((12, upper), (13, lower)):
            if fields[index]:
                table.append((cp, int(fields[index], 16) - cp))
    for src, accepted, bit in (("EastAsianWidth.txt", {"W", "F"}, 128),
                               ("PropList.txt", {"White_Space"}, 256)):
        for start, end, value in codepoints(root / src):
            if value in accepted:
                for i in range(start, end + 1):
                    if bit != 128 or properties[i] & 64:
                        properties[i] |= bit
    print("static const uint32_t properties[] = {")
    for cp, flags in enumerate(properties):
        if not cp or flags != properties[cp - 1]:
            print(f"    0x{(cp << 10) | flags:08x}u,")
    print("};")
    emit_case("lower", lower)
    emit_case("upper", upper)


if __name__ == "__main__":
    generate(Path(sys.argv[1]))
