#!/usr/bin/env python3
"""Optional source-port test. Use a local upstream tarball, never the network."""

import argparse
import hashlib
import os
import pathlib
import subprocess
import tarfile
import tempfile

from qemu_test import Ciel


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("archive", type=pathlib.Path)
    parser.add_argument("--build", type=pathlib.Path, default=pathlib.Path("build"))
    args = parser.parse_args()
    build = args.build.resolve()
    digest = "9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23"
    if hashlib.sha256(args.archive.read_bytes()).hexdigest() != digest:
        parser.error("expected upstream zlib-1.3.1.tar.gz")
    with tempfile.TemporaryDirectory(dir=build) as directory:
        work = pathlib.Path(directory)
        with tarfile.open(args.archive) as archive:
            archive.extractall(work, filter="data")
        src = work / "zlib-1.3.1"
        tree = work / "rootfs"
        (tree / "tests").mkdir(parents=True)
        members = (build / "test.list").read_text().splitlines()
        for name in members:
            target = tree / name
            target.parent.mkdir(parents=True, exist_ok=True)
            os.link(build / "rootfs" / name, target)
        subprocess.run(["sdk/i686-ciel-gcc", "-O2", "-DHAVE_UNISTD_H", "-I", src,
                        *sorted(src.glob("*.c")), src / "test/example.c",
                        "-o", tree / "tests/zlib.elf"], check=True,
                       env={**os.environ, "CIEL_BUILD": str(build)})
        listing = work / "zlib.list"
        listing.write_text("\n".join(members + ["tests/zlib.elf"]) + "\n")
        iso = work / "zlib.iso"
        subprocess.run(["python3", "boot/bios/build_image.py", build / "ciel-test.elf",
                        listing, "boot/bios/loader.asm", work / "boot.img", "--iso", iso],
                       check=True)
        vm = Ciel(str(iso), mem=8, verbose=False)
        try:
            vm.start(extra=("-cpu", "pentium,-apic"))
            vm.select_boot_mode("text")
            assert vm.wait_for_serial("text console ready"), vm.serial()
            vm.run_program("zlib")
            print("Unmodified zlib 1.3.1 example on Pentium, 8 MiB: OK")
        finally:
            vm.stop()
            vm.cleanup()


if __name__ == "__main__":
    main()
