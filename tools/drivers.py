"""Deterministic boot module directory. Dependencies are relative .ko names."""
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
    # PCI vendor 0xffff is reserved for firmware matches.
    ids = [(0xffff, 1)] if pci == "acpi:battery" else sorted({tuple(int(x, 16) for x in pair.split(":")) for pair in pci.split(",")})
    if name in entries or len(name.encode()) >= 64 or len(entries) >= 16:
        raise ValueError(spec)
    entries[name] = ids, deps, hashlib.sha256(Path(path).read_bytes()).digest()
# Keep one record per PCI match. Dependencies refer to the first record
# for a module, even if it has several hardware IDs.
records = [(name, pair) for name in sorted(entries) for pair in entries[name][0]]
if len(records) > 16:
    raise ValueError("driver index exceeds 16 PCI matches")
names = [name for name, _ in records]
with Path(out).open("wb") as stream:
    for name, (vendor, device) in records:
        _, deps, digest = entries[name]
        mask = sum(1 << names.index(d) for d in set(deps))
        stream.write(struct.pack("<HHI64s32s", vendor, device, mask, name.encode(), digest))
