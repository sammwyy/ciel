"""Check Ciel's optional sequence algorithms against the local UCD vectors."""
import ctypes as c
from pathlib import Path
import subprocess
import sys
import tempfile


def cases(path):
    for line in path.read_text().splitlines():
        data = line.partition("#")[0].strip()
        if data and not data.startswith("@"):
            yield data


def scalars(values):
    return (c.c_uint32 * len(values))(*values)


def verify(lib, root):
    ptr = c.POINTER(c.c_uint32)
    lib.ciel_normalize.argtypes = [ptr, c.c_size_t, ptr, c.c_size_t, c.c_int]
    lib.ciel_normalize.restype = c.c_size_t
    lib.ciel_grapheme.argtypes = [ptr, c.c_size_t]
    lib.ciel_grapheme.restype = c.c_size_t
    for func in (lib.ciel_utf8_cells, lib.ciel_utf8_prev, lib.ciel_utf8_offset):
        func.argtypes = [c.c_char_p, c.c_size_t] + ([c.c_size_t] if func == lib.ciel_utf8_offset else [])
        func.restype = c.c_size_t
    count = 0
    for line in cases(root / "NormalizationTest.txt"):
        columns = [[int(x, 16) for x in field.split()] for field in line.split(";")[:5]]
        for i, values in enumerate(columns):
            src = scalars(values)
            for form in (0, 1):
                expected = columns[(2 if i < 3 else 4) - form]
                cap = lib.ciel_normalize(src, len(src), None, 0, form)
                assert cap == len(columns[2 if i < 3 else 4]), line
                out = (c.c_uint32 * cap)()
                size = lib.ciel_normalize(src, len(src), out, cap, form)
                assert size == len(expected) and list(out[:size]) == expected, (line, i, form, list(out))
                count += 1
    print(f"{count} NFC and NFD comparisons: OK")
    count = 0
    for line in cases(root / "auxiliary/GraphemeBreakTest.txt"):
        points = []
        breaks = []
        for token in line.split():
            if token == "\u00f7":
                breaks.append(len(points))
            elif token != "\u00d7":
                points.append(int(token, 16))
        text = "".join(map(chr, points))
        encoded = text.encode()
        assert lib.ciel_utf8_cells(encoded, len(encoded)) == len(breaks) - 1, line
        for i, (start, end) in enumerate(zip(breaks, breaks[1:])):
            src = scalars(points[start:])
            assert lib.ciel_grapheme(src, len(src)) == end - start, (line, start)
            stop = len(text[:end].encode())
            assert lib.ciel_utf8_offset(encoded, len(encoded), i+1) == stop, (line, i)
            assert lib.ciel_utf8_prev(encoded, stop) == len(text[:start].encode()), (line, i)
        count += 1
    print(f"{count} grapheme break sequences: OK")


if __name__ == "__main__":
    root = Path(sys.argv[1] if len(sys.argv) > 1 else "/usr/share/unicode/ucd")
    with tempfile.TemporaryDirectory() as work:
        so = Path(work) / "sequences.so"
        with (Path(work) / "unicode_sequences.h").open("w") as header:
            subprocess.run([sys.executable, "tools/unicode_sequences.py", root], stdout=header, check=True)
        with (Path(work) / "unicode_breaks.h").open("w") as header:
            subprocess.run([sys.executable, "tools/unicode_sequences.py", root, "--breaks"],
                           stdout=header, check=True)
        subprocess.run(["cc", "-shared", "-fPIC", "-O2", "-I", work, "-Ilibraries/libc/include",
                        "-DCIEL_GRAPHEMES", "libraries/libc/text.c", "libraries/libc/sequences.c",
                        "-o", so], check=True)
        verify(c.CDLL(str(so)), root)
