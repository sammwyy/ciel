#!/usr/bin/env python3
"""Give a development VM its own disposable, UUID-selected home disk."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from create_data import create


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("kernel")
    parser.add_argument("members")
    parser.add_argument("--boot")
    parser.add_argument("--timeout")
    parser.add_argument("--data", choices=("auto", "ram", "disk"))
    args, flags = parser.parse_known_args()
    if args.data == "ram" or (args.data == "auto" and not shutil.which("mkfs.ext2")):
        print("Live home in RAM (install e2fsprogs for disk-backed downloads)", flush=True)
        os.execv("tools/run.sh", ["tools/run.sh", *flags])
    with tempfile.TemporaryDirectory(dir=Path(args.kernel).parent) as tmp:
        root = Path(tmp)
        disk, iso = root / "home.img", root / "live.iso"
        identity = create(disk, 128)
        subprocess.run([sys.executable, "boot/bios/build_image.py", args.kernel, args.members,
                        "boot/bios/loader.asm", root / "boot.img", "--iso", iso,
                        "--data-uuid", str(identity), "--boot", args.boot,
                        "--timeout", args.timeout], check=True)
        print("Disposable EXT2 home (128 MiB); files expire when QEMU exits", flush=True)
        return subprocess.call(["tools/run.sh", *flags, "-drive", f"file={disk},format=raw,if=virtio"],
                               env=dict(os.environ, ISO=str(iso)))


if __name__ == "__main__":
    sys.exit(main())
