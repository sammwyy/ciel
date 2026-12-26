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
        expected = {path.parent.name for path in apps.glob("*/manifest")}
        assert expected, "no app sources"
        assert {f"apps/{app}.app/{file}" for app in expected
                for file in ("manifest", "main.elf")} <= names
        assert {n for n in names if not n.startswith("apps/")} == {
            "system/bin/cat.elf", "system/bin/echo.elf",
            "system/lib/libcielwav.so", "system/lib/libcielbmp.so"}
        for member in archive:
            path = Path(member.name)
            assert member.isfile(), path
            if path.parts[0] == "apps":
                assert path.parts[1] in {f"{app}.app" for app in expected}, path
                if path.name == "manifest" or path.parent.name == "assets":
                    continue
            if path.parent.name == "lib":
                assert path.suffix == ".so", path
                elf_type = 3  # ET_DYN
            else:
                assert path.suffix == ".elf", path
                elf_type = 2  # ET_EXEC
            header = archive.extractfile(member).read(20)
            assert header[:4] == b"\x7fELF", path
            assert struct.unpack_from("<H", header, 16)[0] == elf_type, path
    symbols = subprocess.check_output(["nm", "-g", args.kernel], text=True)
    for forbidden in ("selftest_run", "ciel_abi_build", "load_native_apps", "apps_register",
                      "image_decode", "audio_decoder_open"):
        assert forbidden not in symbols, forbidden
    print("boot image contains ring-3 ELF programs, shared objects, media "
          "and no native ABI: OK")


if __name__ == "__main__":
    main()
