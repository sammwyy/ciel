"""Deterministic PCI module directory. Dependencies are relative .ko names."""
import hashlib
from pathlib import Path
import struct
import sys

out, *specs = sys.argv[1:]
entries = {}
for spec in specs:
    pci, fields = spec.split("=")
    path, *deps = fields.split(",")
    name = path.split("/system/drivers/")[1]
    vendor, device = (int(x, 16) for x in pci.split(":"))
    if name in entries or len(name.encode()) >= 64 or len(entries) >= 16:
        raise ValueError(spec)
    entries[name] = vendor, device, deps, hashlib.sha256(Path(path).read_bytes()).digest()
names = sorted(entries)
with Path(out).open("wb") as stream:
    for name in names:
        vendor, device, deps, digest = entries[name]
        mask = sum(1 << names.index(d) for d in set(deps))
        stream.write(struct.pack("<HHI64s32s", vendor, device, mask, name.encode(), digest))
