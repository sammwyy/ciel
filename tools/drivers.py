"""Generate the boot module index. Dependencies are relative .ko names."""
import hashlib
from pathlib import Path
import struct
import sys

MAX_MODULES = 128
MAX_MATCHES = 4096
MAX_DEPENDENCIES = 1024


def match(pair):
    # PCI vendor 0xffff is reserved for firmware matches.
    if pair == "acpi:battery":
        return 0xffff, 1
    vendor, device = (int(x, 16) for x in pair.split(":"))
    if not (0 <= vendor < 0xffff and 0 <= device <= 0xffff):
        raise ValueError(f"invalid PCI ID {pair}")
    return vendor, device


def index(specs):
    entries = {}
    for spec in specs:
        aliases, fields = spec.split("=")
        path, *deps = fields.split(",")
        name = path.partition("/system/drivers/")[2]
        if (name in entries or len(name.encode()) >= 64 or not name.endswith(".ko") or
                any(part in ("", ".", "..") for part in name.split("/"))):
            raise ValueError(spec)
        ids = sorted({match(pair) for pair in aliases.split(",")})
        entries[name] = ids, sorted(set(deps)), hashlib.sha256(Path(path).read_bytes()).digest()
    if not 0 < len(entries) <= MAX_MODULES:
        raise ValueError("invalid module count")

    # Emit dependencies first. Backward references make cycles impossible
    # and keep the kernel's validation independent of host tooling.
    numbers, visiting = {}, set()

    def visit(name):
        if name in numbers:
            return
        if name in visiting or name not in entries:
            raise ValueError(f"cyclic or missing dependency {name}")
        visiting.add(name)
        for dep in entries[name][1]:
            visit(dep)
        visiting.remove(name)
        numbers[name] = len(numbers)

    for name in sorted(entries):
        visit(name)

    records, matches, dependencies = bytearray(), bytearray(), bytearray()
    for name in numbers:
        ids, deps, digest = entries[name]
        first, offset = len(matches) // 4, len(dependencies) // 2
        if first + len(ids) > MAX_MATCHES or offset + len(deps) > MAX_DEPENDENCIES:
            raise ValueError("too many driver matches or dependencies")
        records += struct.pack("<64s32sHHHH", name.encode(), digest, first,
                               len(ids), offset, len(deps))
        for pair in ids:
            matches += struct.pack("<HH", *pair)
        for dep in deps:
            dependencies += struct.pack("<H", numbers[dep])
    header = struct.pack("<4sHHHH", b"CDI2", len(entries), len(matches) // 4,
                         len(dependencies) // 2, 0)
    return header + records + matches + dependencies


if __name__ == "__main__":
    Path(sys.argv[1]).write_bytes(index(sys.argv[2:]))
