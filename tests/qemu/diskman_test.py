"""Exercise the trusted dialog on a new 12 MiB image, never a host device."""
from contextlib import contextmanager
from pathlib import Path
import subprocess
import struct
import sys
import tempfile
import time

from accounts_test import create, image
from preferences_test import login, relogin
from qemu_test import Ciel


@contextmanager
def boot(iso, disk, profile):
    vm = Ciel(str(iso), mem=8, verbose=False)
    try:
        vm.start([disk, profile])
        login(vm)
        yield vm
        vm.line("shutdown")
        assert vm.proc.wait(timeout=15) == 0
        assert "KERNEL PANIC" not in vm.serial()
    finally:
        vm.stop()
        vm.cleanup()


def start_manager(vm, command="diskman", allow=True):
    start = len(vm.serial())
    vm.line(command)
    assert vm.wait_for_serial("[disk] access prompt", 5, start), vm.serial()[start:]
    if allow:
        time.sleep(.55)
        vm.key("ctrl", "ret")
    else:
        vm.key("ret")
    assert vm.wait_for_serial("authorized" if allow else "view only", 5, start), vm.serial()[start:]
    time.sleep(.25)
    return start


def close(vm):
    start = len(vm.serial())
    vm.key("alt", "f4")
    assert vm.wait_for_serial("ring 3 exit status 0\n", 5, start), vm.serial()[start:]


def text_console(build, disk):
    vm = Ciel(str(build / "ciel-test.iso"), mem=8, verbose=False)
    try:
        vm.start([disk])
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("text console ready"), vm.serial()
        vm.start_jobs("diskman list", "ring 3 exit status 0")
        assert "access prompt" not in vm.serial()
        start = start_manager(vm, "diskman shell")
        for cmd, marker in [("list", "ata0p1"), ("unmount atapi2", "Access denied"),
                            ("remember ata0p1 Session", "Done: ata0p1"),
                            ("unmount ata0p1", "Done: ata0p1"),
                            ("mount ata0p1", "Done: ata0p1"), ("list", "/volumes/Session"),
                            ("exit", "ring 3 exit status 0")]:
            pos = len(vm.serial())
            vm.line(cmd)
            assert vm.wait_for_serial(marker, 5, pos), vm.serial()[start:]
        assert vm.serial()[start:].count("access prompt") == 1
        start = start_manager(vm, "diskman unmount ata0p1", False)
        assert vm.wait_for_serial("ring 3 exit status 1", 5, start), vm.serial()[start:]
        start = start_manager(vm, "umount /volumes/Session")
        assert vm.wait_for_serial("Done: ata0p1", 5, start), vm.serial()[start:]
    finally:
        vm.stop()
        vm.cleanup()


def large_disk(build):
    """Optional full-media scan on a sparse, newly created 2 GiB ATA disk."""
    with tempfile.TemporaryDirectory() as tmp:
        disk = Path(tmp) / "large.img"
        with disk.open("xb") as image_file:
            image_file.truncate(2 << 30)
        vm = Ciel(str(build / "ciel.iso"), mem=8, verbose=False)
        try:
            vm.start([disk], extra=["-accel", "kvm", "-accel", "tcg"])
            assert vm.wait_for_serial("desktop starting"), vm.serial()
            vm.key("ctrl", "alt", "t")
            assert vm.wait_for_serial("[page] shell.elf")
            start = start_manager(vm)
            vm.key("1")
            vm.key("ret")
            time.sleep(1)
            vm.key("esc")
            time.sleep(.7)
            with disk.open("rb", buffering=0) as source:
                assert not any(source.read(512))
                vm.key("1")
                vm.key("ret")
                deadline = time.monotonic() + 600
                while time.monotonic() < deadline:
                    time.sleep(1)
                    source.seek(0)
                    if any(source.read(512)):
                        break
                    assert "KERNEL PANIC" not in vm.serial()
                else:
                    raise AssertionError(vm.serial()[start:])
            time.sleep(.4)
            vm.key("down")
            vm.key("1")
            assert vm.wait_for_serial("/volumes/DATA", 8, start), vm.serial()[start:]
        finally:
            vm.stop()
            vm.cleanup()
        volume = Path(tmp) / "volume.img"
        with disk.open("rb") as source, volume.open("xb") as target:
            start, size = struct.unpack_from("<II", source.read(512), 454)
            assert (start, size) == (2048, 2047 * 2048)
            source.seek(start * 512)
            # A newly formatted FAT16 volume only has metadata in its first MiB.
            target.write(source.read(1 << 20))
            target.truncate(size * 512)
        subprocess.run(["fsck.fat", "-n", volume], check=True)
        print("8 MiB: 2 GiB ATA disk, 2047 MiB FAT16 create and mount: OK")


def run(build):
    with tempfile.TemporaryDirectory() as tmp:
        home = Path(tmp)
        disk, profile = home / "empty.img", home / "profile.img"
        with disk.open("xb") as f:
            f.truncate(12 << 20)
        ident = create(profile, users=["alice:admins", "bob"], ask=lambda _: "")
        iso = image(home, build, ident, "fast")
        with boot(iso, disk, profile) as vm:
            vm.run_program("diskprobe", args="empty")
            start_manager(vm, allow=False)
            vm.key("1")
            close(vm)
            assert not any(disk.read_bytes())
            start = start_manager(vm)
            vm.key("f10")
            vm.key("ret")  # Disk > New volume
            vm.key("ret")
            time.sleep(1)
            vm.key("down")
            vm.key("shift", "f10")
            vm.key("down")
            vm.key("ret")  # Mount via the context menu
            assert vm.wait_for_serial("/volumes/DATA", 15, start), vm.serial()[start:]
            vm.key("4")
            vm.line("Work")
            assert vm.wait_for_serial("/volumes/Work", 5, start), vm.serial()[start:]
            vm.key("3")
            close(vm)
            assert vm.serial()[start:].count("access prompt") == 1
            vm.run_program("diskprobe", args="write")
            relogin(vm, second=True)
            vm.run_program("diskprobe", args="read")
            vm.start_jobs("diskman", "'Disk Manager'")
            start = len(vm.serial())
            vm.key("down")
            vm.key("2")
            close(vm)
            assert "prompt" not in vm.serial()[start:]
        volume = home / "partition.img"
        volume.write_bytes(disk.read_bytes()[1 << 20:])
        subprocess.run(["fsck.fat", "-n", volume], check=True)
        text_console(build, disk)
        # No matching device, then a cloned FAT serial: neither boot may
        # assign the configured alias to a different or ambiguous volume.
        for devices in ([profile], [disk, profile]):
            vm = Ciel(str(iso), mem=8, verbose=False)
            try:
                clone = home / "clone.img"
                if len(devices) == 2:
                    clone.write_bytes(disk.read_bytes())
                vm.start(devices, virtio=clone if clone.exists() else None)
                login(vm)
                assert "/volumes/Work" not in vm.serial(), vm.serial()
                vm.line("shutdown")
                assert vm.proc.wait(timeout=15) == 0
            finally:
                vm.stop()
                vm.cleanup()
        with boot(iso, disk, profile) as vm:
            vm.run_program("diskprobe", args="read")
            start = start_manager(vm)
            for key in ("down", "4", "2", "2", "ret"):
                vm.key(key)
            assert any(disk.read_bytes()[446:510])
            vm.key("2")
            vm.key("ctrl", "ret")
            close(vm)
            assert vm.serial()[start:].count("access prompt") == 1
            vm.run_program("diskprobe", args="empty")
        assert not any(disk.read_bytes()[446:510])
        subprocess.run(["e2fsck", "-fn", profile], check=True)
    print("8 MiB: disk consent, FAT16 CRUD, read-only relogin and system mount names: OK")


if __name__ == "__main__":
    (large_disk if "--large" in sys.argv else run)(Path(sys.argv[1]))
