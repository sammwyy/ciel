"""Exercise disk reads in ring 3, using only freshly created test images."""
import argparse
from pathlib import Path
import subprocess
import tempfile

from qemu_test import Ciel


def fat_image(work, bits):
    path = work / f"disk{bits}.img"
    subprocess.run(["mkfs.fat", "-C", "-F", str(bits), "-n", f"VOL{bits}",
                    path, "65536"], check=True)
    subprocess.run(["mcopy", "-i", path, "-", "::VALUE.TXT"],
                   input=f"disk-{bits}-payload\n".encode(), check=True)
    return path


def check_reads(iso, work):
    disks = [fat_image(work, bits) for bits in (16, 32)]
    vm = Ciel(iso, mem=8, verbose=False)
    try:
        vm.start(disks)
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("[tty] text console ready"), vm.serial()
        for bits in (16, 32, 16):
            log = vm.run_program("cat", args=f"/volumes/VOL{bits}/VALUE.TXT")
            assert f"disk-{bits}-payload" in log, log
    finally:
        vm.stop()
        vm.cleanup()
    print("8 MiB ring-3 FAT16 and FAT32 reads: OK")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--iso", default="build/ciel-test.iso")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        check_reads(args.iso, Path(tmp))
