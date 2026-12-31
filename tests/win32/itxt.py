"""Reproduce the short uncompressed iTXt length emitted by early libpng 1.6."""
from pathlib import Path
from struct import pack
import sys
from zlib import compress, crc32


def chunk(kind, data, missing=0):
    return pack(">I", len(data) - missing) + kind + data + pack(">I", crc32(kind + data))


Path(sys.argv[1]).write_bytes(
    b"\x89PNG\r\n\x1a\n" +
    chunk(b"IHDR", pack(">IIBBBBB", 1, 1, 8, 2, 0, 0, 0)) +
    chunk(b"iTXt", b"Ciel\0\0\0\0\0Text", missing=2) +
    chunk(b"IDAT", compress(b"\0abc")) +
    chunk(b"IEND", b""))
