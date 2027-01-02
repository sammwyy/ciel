"""Generate the boot module index. Dependencies are relative .ko names."""
import hashlib
from pathlib import Path
import re
import struct
import sys

MAX_MODULES = 128
MAX_MATCHES = 4096
MAX_DEPENDENCIES = 1024
HINTS = ("acpi:battery", "usb:host", "ps2:aux", "isa:sb16", "apm:bios",
         "acpi:lid", "acpi:video", "acpi:thermal", "ps2:synaptics", "usb:network",
         "acpi:power", "ps2:alps", "usb:audio")


def match(pair):
    if pair in HINTS:
        return ((0xffff, HINTS.index(pair) + 1),)
    if re.fullmatch(r"class:[0-9a-fA-F]{6}", pair):
        return ((0xffff, 0x100 | int(pair[-2:], 16)), (int(pair[6:10], 16), 0))
    if not re.fullmatch(r"[\da-fA-F]{1,4}:[\da-fA-F]{1,4}(@[\da-fA-F]{2})?", pair):
        raise ValueError(f"invalid PCI ID {pair}")
    pci, _, rev = pair.partition("@")
    vendor, device = (int(x, 16) for x in pci.split(":"))
    if vendor == 0xffff:
        raise ValueError(f"reserved PCI vendor {pair}")
    prefix = ((0xffff, 0x200 | int(rev, 16)),) if rev else ()
    return prefix + ((vendor, device),)


def index(specs):
    entries = {}
    for spec in specs:
        aliases, fields = spec.split("=")
        path, *deps = fields.split(",")
        name = path.partition("/system/drivers/")[2]
        if (name in entries or len(name.encode()) >= 64 or not name.endswith(".ko") or
                any(part in ("", ".", "..") for part in name.split("/"))):
            raise ValueError(spec)
        ids = [slot for alias in sorted({match(pair) for pair in aliases.split(",")})
               for slot in alias]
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

    # Preserve the single-interface policy when moving fallback drivers
    # off the kernel's INIT_FALLBACK list.
    priority = {"network/e1000.ko": 0, "network/rtl8821ce.ko": 1,
                "video/svga.ko": 1,
                "network/cdc-ether.ko": 3, "network/asix.ko": 3, "network/rtl8152.ko": 3}
    for name in sorted(entries, key=lambda name: (priority.get(name, 2), name)):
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
