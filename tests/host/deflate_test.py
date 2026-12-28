"""Cross-check the native streaming filters against an independent codec."""
from pathlib import Path
import random
import subprocess
import tempfile
import zlib


with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "filter"
    subprocess.run(["cc", "-O2", "-Wall", "-Werror", "-Ilibraries/libdeflate/include",
                    "libraries/libdeflate/deflate.c", "-x", "c", "-", "-o", exe], check=True,
                   input=b"""
#include <deflate.h>
#include <stdlib.h>
#include <stdio.h>
static int pull(void *ctx, void *p, unsigned n) { return fread(p, 1, n, stdin); }
static int push(void *ctx, const void *p, unsigned n) { return fwrite(p, 1, n, stdout) != n; }
int main(int argc, char **argv) {
    codec_stream_t f = {0, pull, push};
    return argc == 2 ? deflate_encode(f, atoi(argv[1])) :
                       deflate_decode(f, atoi(argv[1]), atoi(argv[2]));
}
""")
    for fmt, window in enumerate((-15, 15, 31)):
        for plain in (b"", b"\0", b"xyz" * 65000, random.Random(17).randbytes(66000),
                      bytes(range(256)) * 400):
            compress = [exe, str(fmt)]
            expand = [*compress, str(len(plain))]
            packed = subprocess.check_output(compress, input=plain)
            assert zlib.decompress(packed, window) == plain
            for level in (0, 1, 9):
                codec = zlib.compressobj(level, wbits=window)
                packed = codec.compress(plain) + codec.flush()
                assert subprocess.check_output(expand, input=packed) == plain
                for bad in (packed[:-1], packed + b"x"):
                    assert subprocess.run(expand, input=bad, stdout=subprocess.DEVNULL).returncode == 255
                if plain:
                    assert subprocess.run([*compress, str(len(plain)-1)], input=packed,
                                          stdout=subprocess.DEVNULL).returncode == 255
            if fmt:
                bad = packed[:-1] + bytes([packed[-1] ^ 1])
                assert subprocess.run(expand, input=bad, stdout=subprocess.DEVNULL).returncode == 255
    print("Raw DEFLATE, zlib, gzip, checksums, output limits and framing: OK")
