#!/usr/bin/env python3
"""Ensure the boot image cannot load the retired ring-0 application ABI."""

import argparse
from pathlib import Path
import struct
import subprocess
import tarfile


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--kernel", default="build/ciel.elf")
    parser.add_argument("--initrd", default="build/ramfs.tar")
    args = parser.parse_args()

    with tarfile.open(args.initrd) as archive:
        names = set(archive.getnames())
        apps = Path(__file__).resolve().parents[2] / "apps"
        expected = {path.parent.name for path in apps.glob("*/main.c")}
        assert expected, "no GUI sources"
        assert {n for n in names if n.startswith("gui/")} == {
            f"gui/{app}.{ext}" for app in expected for ext in ("app", "elf")
        }
        for member in archive:
            path = Path(member.name)
            assert member.isfile(), path
            if path.parent == Path("gui") and path.suffix == ".app":
                assert b"name=" in archive.extractfile(member).read(), path
                continue
            if path.parent == Path("media") and path.suffix in (".bmp", ".wav"):
                continue
            if path.parent == Path("lib"):
                assert path.suffix == ".so", path
                elf_type = 3  # ET_DYN
            else:
                assert path.parent in (Path("."), Path("gui")) and path.suffix == ".elf", path
                elf_type = 2  # ET_EXEC
            header = archive.extractfile(member).read(20)
            assert header[:4] == b"\x7fELF", path
            assert struct.unpack_from("<H", header, 16)[0] == elf_type, path
    symbols = subprocess.check_output(["nm", "-g", args.kernel], text=True)
    for forbidden in ("ciel_abi_build", "load_native_apps", "apps_register",
                      "image_decode", "audio_decoder_open"):
        assert forbidden not in symbols, forbidden
    print("boot image contains ring-3 ELF programs, shared objects, media "
          "and no native ABI: OK")


if __name__ == "__main__":
    main()
