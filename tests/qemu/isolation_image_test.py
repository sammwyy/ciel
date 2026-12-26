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
        names = archive.getnames()
        assert names and "hello.elf" in names, names
        assert "media/demo.bmp" in names, names
        assert "media/demo.wav" in names, names
        libraries = ("lib/libcielbmp.so", "lib/libcielwav.so",
                     "lib/libcielstate.so", "lib/libcielchain.so",
                     "lib/libcieltls.so", "lib/libcielrt.so",
                     "lib/libcielgd.so", "lib/libcielconsumer.so",
                     "lib/libcielversioned.so",
                     "lib/libcielversionconsumer.so",
                     "lib/libciellarge.so")
        for library in libraries:
            assert library in names, names
            header = archive.extractfile(library).read(20)
            assert header[:4] == b"\x7fELF" and \
                   struct.unpack_from("<H", header, 16)[0] == 3, library
        assert archive.extractfile("media/demo.bmp").read(2) == b"BM"
        assert archive.extractfile("media/demo.wav").read(4) == b"RIFF"
        manifests = [m for m in archive
                     if m.name.startswith("gui/") and m.name.endswith(".app")]
        apps = Path(__file__).resolve().parents[2] / "apps"
        expected = {path.parent.name for path in apps.glob("*/main.c")}
        assert expected, "no GUI sources"
        assert {m.name for m in manifests} == {f"gui/{app}.app" for app in expected}
        assert {n for n in names if n.startswith("gui/") and n.endswith(".elf")} == {
            f"gui/{app}.elf" for app in expected}
        for manifest in manifests:
            # Start-menu metadata is plain key=value text, never code.
            text = archive.extractfile(manifest).read()
            assert not text.startswith(b"\x7fELF"), manifest.name
            assert b"name=" in text, manifest.name
            source = apps / Path(manifest.name).stem / "manifest.app"
            assert text == source.read_bytes(), source
        assert all(member.isfile() and (
            member.name in (*libraries, "media/demo.bmp", "media/demo.wav") or
            member in manifests or
            ("/" not in member.name or member.name.startswith("gui/")) and
            member.name.endswith(".elf")) for member in archive), names
    symbols = subprocess.check_output(["nm", "-g", args.kernel], text=True)
    for forbidden in ("ciel_abi_build", "load_native_apps", "apps_register",
                      "image_decode", "audio_decoder_open"):
        assert forbidden not in symbols, forbidden
    print("boot image contains ring-3 ELF programs, shared objects, media "
          "and no native ABI: OK")


if __name__ == "__main__":
    main()
