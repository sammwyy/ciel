"""Build upstream sources into a private copy of the Ciel test image."""
import argparse
import contextlib
import hashlib
import os
from pathlib import Path
import subprocess
import tarfile
import tempfile
import zipfile

from qemu_test import Ciel


@contextlib.contextmanager
def source_port(name, digest, compile_port, *, disk=None, identity=None, argv=None, cxx=False):
    parser = argparse.ArgumentParser()
    parser.add_argument("archive", type=Path)
    parser.add_argument("--build", type=Path, default=Path("build"))
    args = parser.parse_args(argv)
    build = args.build.resolve()
    if hashlib.sha256(args.archive.read_bytes()).hexdigest() != digest:
        parser.error(f"expected upstream {name} archive")
    with tempfile.TemporaryDirectory(dir=build) as directory:
        work = Path(directory)
        if zipfile.is_zipfile(args.archive):
            with zipfile.ZipFile(args.archive) as archive:
                archive.extractall(work)
        else:
            with tarfile.open(args.archive) as archive:
                archive.extractall(work, filter="data")
        tree = work / "rootfs"
        tests = tree / "tests"
        tests.mkdir(parents=True)

        def cc(*flags):
            compiler = "sdk/i686-ciel-clang++" if cxx else "sdk/i686-ciel-gcc"
            subprocess.run([compiler, *flags], check=True,
                           env={**os.environ, "CIEL_BUILD": str(build)})

        compile_port(work / name, tests, cc)
        extra = sorted(str(p.relative_to(tree)) for p in tests.rglob("*") if p.is_file())
        members = (build / "test.list").read_text().splitlines()
        for member in members:
            target = tree / member
            target.parent.mkdir(parents=True, exist_ok=True)
            os.link(build / "rootfs" / member, target)
        listing = work / "port.list"
        listing.write_text("\n".join(members + extra) + "\n")
        iso = work / "port.iso"
        profile = ["--data-uuid", str(identity)] if disk else []
        subprocess.run(["python3", "boot/bios/build_image.py", build / "ciel-test.elf",
                        listing, "boot/bios/loader.asm", work / "boot.img", "--iso", iso, *profile],
                       check=True)
        vm = Ciel(str(iso), mem=8, verbose=False)
        try:
            vm.start([disk] if disk else [], extra=("-cpu", "pentium,-apic"))
            vm.select_boot_mode("text")
            assert vm.wait_for_serial("text console ready"), vm.serial()
            yield vm
        finally:
            if vm.proc and vm.proc.poll() is None:
                vm.stop()
            vm.cleanup()
