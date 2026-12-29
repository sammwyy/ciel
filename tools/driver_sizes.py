"""Report shipped x86 driver costs, excluding stale build products."""
from collections import defaultdict
from pathlib import Path
import re
import subprocess
import sys


def module(path):
    groups = [0, 0, 0]
    for line in subprocess.check_output(["readelf", "-SW", path], text=True).splitlines():
        fields = line.partition("]")[2].split()
        if len(fields) < 10 or fields[1] not in ("PROGBITS", "NOBITS"):
            continue
        size, flags, align = int(fields[4], 16), fields[6], max(1, int(fields[9]))
        if not size or "A" not in flags:
            continue
        i = 2 if "W" in flags else 0 if "X" in flags else 1
        groups[i] = (groups[i] + align - 1) // align * align + size
    raw = subprocess.check_output(["size", path], text=True).splitlines()[1].split()[3]
    return path.stat().st_size, raw, "/".join(str((n + 4095) // 4096 * 4) for n in groups)


def builtins(path):
    # GNU ld map: count retained input sections, not discarded sections,
    # debug records, linker padding or the size of unlinked .o files.
    totals = defaultdict(lambda: [0, 0])
    section = ""
    for line in path.read_text().splitlines():
        if line.startswith("."):
            section = line.split()[0]
        if section not in (".text", ".rodata", ".data", ".bss"):
            continue
        match = re.search(r"\b0x[\da-f]+\s+(0x[\da-f]+)\s+.*?/kernel/(.+?)\.o$", line)
        if match:
            totals[match[2]][section == ".bss"] += int(match[1], 16)
    return totals


def main(build):
    print("Module,File B,size B,Text/RO/RW KiB")
    for name in (build / "live.list").read_text().splitlines():
        if name.endswith(".ko"):
            print(Path(name).name, *module(build / "rootfs" / name), sep=",")
    print("Kernel input,Image B,Resident B")
    for name, (image, bss) in sorted(builtins(build / "ciel.map").items()):
        print(name, image, image + bss, sep=",")


if __name__ == "__main__":
    main(Path(sys.argv[1] if len(sys.argv) > 1 else "build"))
