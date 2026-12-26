"""Build the fixed-width, bounded v1 provider directory from installed DSOs."""
from pathlib import Path
import struct
import sys

source, dest, *installed = sys.argv[1:]
records = set()
for line in Path(source).read_text().splitlines():
    if not line or line.startswith("#"):
        continue
    family, fmt, mime, name, offset, signature = line.split()
    if name not in installed:
        continue
    magic = bytes.fromhex(signature)
    if not (len(fmt) < 12 and len(mime) < 24 and len(name) < 64 and
            0 < len(magic) <= 8 and 0 <= int(offset) <= 64 - len(magic)):
        raise ValueError(line)
    records.add(struct.pack("6B12s24s64s8s", 1, {"image": 1, "audio": 2}[family],
                            1, 1, int(offset), len(magic), fmt.encode(), mime.encode(),
                            name.encode(), magic))
if len(records) > 32:
    raise ValueError("too many providers")
Path(dest).write_bytes(b"".join(sorted(records)))
