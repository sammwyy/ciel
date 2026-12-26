"""Exercise disk reads in ring 3, using only freshly created test images."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

from qemu_test import Ciel


def check_launcher(iso, work):
    # Exercise the actual make run hardware, including the shared PCI IRQ.
    source = work / "usb-root"
    source.mkdir()
    (source / "sample.txt").write_text("Ciel USB\n")
    vm = Ciel(iso, mem=256, verbose=False)
    env = dict(os.environ, ISO=iso, MEM=str(vm.mem), AUDIODEV="driver=none,id=ciel-audio",
               USB_IMAGE=str(work / "usb.img"), USB_SOURCE=str(source), USB_SIZE="64M")
    try:
        with open(vm.serial_path, "w") as log:
            vm.launch(["tools/run.sh", "--headless", "--serial-stdio", "-no-reboot",
                       "-qmp", f"tcp:127.0.0.1:{vm.qmp_port},server,nowait"],
                      env=env, stdout=log)
        assert vm.wait_for_serial("desktop starting"), vm.serial()
        vm.key("ctrl", "alt", "t")
        assert vm.wait_for_serial("opened window"), vm.serial()
        vm.run_program("cat", args="/volumes/CIELUSB/sample.txt")
        vm.cmd("device_del", id="ciel-storage")
        assert vm.wait_for_serial("storage device removed"), vm.serial()
        vm.run_program("cat", args="/system/docs/README.txt")
    finally:
        vm.stop()
        vm.cleanup()
    print("Production launcher: USB read, disconnect and responsive desktop: OK")


def fat_image(work, bits):
    path = work / f"disk{bits}.img"
    subprocess.run(["mkfs.fat", "-C", "-F", str(bits), "-n", f"VOL{bits}",
                    path, "65536"], check=True)
    subprocess.run(["mcopy", "-i", path, "-", "::VALUE.TXT"],
                   input=f"disk-{bits}-payload\n".encode(), check=True)
    if bits == 32:
        source = work / "stream.bin"
        with source.open("wb") as f:
            for i in range(12 * 1024):
                f.write(bytes([i & 255]) * 1024)
        subprocess.run(["mcopy", "-i", path, source, "::STREAM.BIN"], check=True)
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
        vm.run_program("profileprobe", args="stream")
    finally:
        vm.stop()
        vm.cleanup()
    print("8 MiB: ring-3 FAT16/FAT32 cat and 12 MiB stream: OK")


def check_profile(work):
    disk = work / "data.img"
    identity = subprocess.check_output(["python3", "tools/create_data.py", disk],
                                       text=True).strip()
    image, iso = work / "data-boot.img", work / "data.iso"
    subprocess.run(["python3", "boot/bios/build_image.py", "build/ciel-test.elf",
                    "build/ramfs-test.tar", "boot/bios/loader.asm", image,
                    "--data-uuid", identity], check=True)
    subprocess.run(["xorriso", "-as", "mkisofs", "-o", iso, "-volid", "CIEL",
                    "-b", "boot/ciel-boot.img", "-no-emul-boot", "-boot-load-size", "4",
                    "-boot-info-table", "-graft-points", f"/boot/ciel-boot.img={image}"],
                   stderr=subprocess.DEVNULL, check=True)
    for first in (True, False):
        vm = Ciel(str(iso), mem=8, verbose=False)
        try:
            if first:
                vm.start([disk])
            else:
                vm.start(virtio=disk)
            vm.select_boot_mode("text")
            assert vm.wait_for_serial("[tty] text console ready"), vm.serial()
            assert "persistent profile active" in vm.serial(), vm.serial()
            if first:
                vm.run_program("bundleprobe")
            vm.run_program("profileprobe", args="init" if first else "")
            pids = vm.start_jobs("alpha", "ring 3 exit status 27\n")
            assert len(pids) == 2, vm.serial()
            vm.line("shutdown")
            assert vm.proc.wait(timeout=10) == 0
        finally:
            vm.stop()
            vm.cleanup()
        subprocess.run(["e2fsck", "-fn", disk], check=True)
    print("8 MiB: ATA to VirtIO reboot, persistent profile, catalog and private libraries: OK")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--iso", default="build/ciel-test.iso")
    parser.add_argument("--production", default="build/ciel.iso")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        check_launcher(args.production, Path(tmp))
        check_reads(args.iso, Path(tmp))
        check_profile(Path(tmp))
