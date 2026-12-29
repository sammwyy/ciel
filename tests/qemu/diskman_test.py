"""Exercise the trusted dialog on a new 12 MiB image, never a host device."""
from contextlib import contextmanager
import hashlib
from pathlib import Path
import shutil
import subprocess
import struct
import sys
import tempfile
import time
import zlib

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
            vm.start([disk])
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


def formats(build):
    with tempfile.TemporaryDirectory() as tmp:
        disk = Path(tmp) / "formats.img"
        with disk.open("xb") as f:
            f.truncate(200 << 20)
        vm = Ciel(str(build / "ciel.iso"), mem=8, verbose=False)
        try:
            vm.start([disk])
            vm.select_boot_mode("text")
            assert vm.wait_for_serial("text console ready")
            start_manager(vm, "diskman shell")

            def command(line, confirm=None):
                start = len(vm.serial())
                vm.line(line)
                if confirm:
                    assert vm.wait_for_serial("confirm:", 5, start), vm.serial()[start:]
                    vm.line(confirm)
                assert vm.wait_for_serial("diskman> ", 12, start), vm.serial()[start:]
                return vm.serial()[start:]

            assert "diskman:" in command("create ata0 32 DATA fat32")
            assert "diskman:" in command("create ata0 33 DATA fat32 quick", "ata1")
            with disk.open("rb") as f:
                assert not any(f.read(2 << 20))
            assert "/volumes/DATA" in command("create ata0 33 DATA fat32 quick", "ata0")
            assert "Done:" in command("unmount ata0p1")
            assert "/volumes/WORK" in command("create ata0 166 WORK ext2 quick", "ata0")
            assert "Done:" in command("rw ata0p2")
            vm.line("exit")
            vm.line("echo roundtrip > /volumes/WORK/check")
            vm.line("shutdown")
            assert vm.proc.wait(timeout=15) == 0
        finally:
            vm.stop()
            vm.cleanup()
        with disk.open("rb") as f:
            table = f.read(512)
            for i, (kind, offset, mib) in enumerate(((0x0c, 1, 33), (0x83, 34, 166))):
                assert struct.unpack_from("<B3xII", table, 450 + i * 16) == (kind, offset * 2048, mib * 2048)
                volume = Path(tmp) / f"p{i}.img"
                with volume.open("xb") as part:
                    for j in range(0, mib, 128):
                        f.seek((offset + j) << 20)
                        part.seek(j << 20)
                        part.write(f.read(1 << 20))
                    part.truncate(mib << 20)
                if not i:
                    subprocess.run(["fsck.fat", "-n", volume], check=True)
                else:
                    subprocess.run(["e2fsck", "-fn", volume], check=True)
                    assert b"roundtrip" in subprocess.check_output(["debugfs", "-R", "cat check", volume])
    print("8 MiB: quick FAT32 and EXT2, consent, auto-mount and write: OK")


def gpt(build):
    with tempfile.TemporaryDirectory() as tmp:
        disk = Path(tmp) / "gpt.img"
        with disk.open("xb") as f:
            f.truncate(40974 << 20)
        vm = Ciel(str(build / "ciel.iso"), mem=8, verbose=False)
        try:
            vm.start([disk])
            vm.select_boot_mode("text")
            assert vm.wait_for_serial("text console ready")
            start_manager(vm, "diskman shell")
            for cmd, confirm in [
                ("create ata0 12 TEST fat16 quick gpt", "ata0"),
                ("unmount ata0p1", ""),
                ("create ata0 40960 WORK ext4 quick", "ata0"),
                ("unmount ata0p2", ""),
                ("delete ata0p1", "ata0p1"),
                ("create ata0 12 NEW fat16 quick", "ata0"),
                ("mount ata0p2", ""),
                ("rw ata0p2", ""),
            ]:
                start = len(vm.serial())
                vm.line(cmd)
                if confirm:
                    assert vm.wait_for_serial("confirm:" if cmd.startswith("create") else
                                              "to delete ata0p1:", 5, start), vm.serial()[start:]
                    vm.line(confirm)
                assert vm.wait_for_serial("Done:", 60, start), (cmd, vm.serial()[start:])
            vm.line("exit")
            vm.start_jobs("mkdir /volumes/WORK/data", "ring 3 exit status 0")
            vm.start_jobs("cp /apps/diskman.app/main.elf /volumes/WORK/data/test", "ring 3 exit status 0")
            vm.start_jobs("echo extents > /volumes/WORK/data/test", "ring 3 exit status 0")
            vm.line("shutdown")
            assert vm.proc.wait(timeout=15) == 0
        finally:
            vm.stop()
            vm.cleanup()
        with disk.open("rb") as f:
            assert f.read(512)[450] == 0xee
            last = (40974 << 11) - 1
            copies = []
            for block in (1, last):
                f.seek(block * 512)
                header = bytearray(f.read(92))
                assert header[:8] == b"EFI PART"
                expected = struct.unpack_from("<I", header, 16)[0]
                header[16:20] = bytes(4)
                assert zlib.crc32(header) == expected
                assert struct.unpack_from("<QQ", header, 24) == (block, last + 1 - block)
                table, count, stride, crc = struct.unpack_from("<QIII", header, 72)
                f.seek(table * 512)
                copies.append(f.read(count * stride))
                assert zlib.crc32(copies[-1]) == crc
            assert copies[0] == copies[1]
            for i, (start, end, label) in enumerate(((1, 13, "NEW"), (13, 40973, "WORK"))):
                entry = copies[0][i * 128:(i + 1) * 128]
                assert struct.unpack_from("<QQ", entry, 32) == (start << 11, (end << 11) - 1)
                assert entry[56:].decode("utf-16-le").rstrip("\0") == label
            volume = Path(tmp) / "ext4.img"
            with volume.open("xb") as part:
                # Keep the offline check sparse: metadata starts each group,
                # and only group zero contains a journal or user files.
                part.truncate(40 << 30)
                for mib in range(0, 40960, 128):
                    f.seek((13 + mib) << 20)
                    part.seek(mib << 20)
                    part.write(f.read(256 << 10 if mib else 6 << 20))
            subprocess.run(["e2fsck", "-fn", volume], check=True)
            features = subprocess.check_output(["dumpe2fs", "-h", volume])
            assert b"extent" in features and b"has_journal" in features
            assert b"extents" in subprocess.check_output(["debugfs", "-R", "cat data/test", volume])
        print("8 MiB: GPT, 40 GiB EXT4, auto-mount, delete, reuse and both CRCs: OK")


def portable(build, kind):
    with tempfile.TemporaryDirectory() as tmp:
        disk = Path(tmp) / "external.img"
        with disk.open("xb") as f:
            f.truncate(66 << 20)
        vm = Ciel(str(build / "ciel.iso"), mem=8, verbose=False)
        try:
            vm.start([disk])
            vm.select_boot_mode("text")
            assert vm.wait_for_serial("text console ready")
            start_manager(vm, "diskman shell")
            start = len(vm.serial())
            vm.line(f"create ata0 64 EXTERNAL {kind} quick gpt")
            assert vm.wait_for_serial("confirm:", 5, start)
            vm.line("ata0")
            assert vm.wait_for_serial("/volumes/EXTERNAL", 18, start)
            vm.start_jobs("rw ata0p1", "Done: ata0p1")
            vm.line("exit")
            path = "/volumes/EXTERNAL"
            vm.start_jobs(f"mkdir {path}/Docs", "ring 3 exit status 0")
            vm.start_jobs(f"echo portable > {path}/Docs/proof.txt", "ring 3 exit status 0")
            vm.start_jobs(f"cp /apps/diskman.app/main.elf {path}/large", "ring 3 exit status 0")
            vm.line("shutdown")
            assert vm.proc.wait(timeout=15) == 0
        except Exception:
            print(vm.serial()[-1400:])
            raise
        finally:
            vm.stop()
            vm.cleanup()
        volume = Path(tmp) / "p1.img"
        with disk.open("rb") as src, volume.open("xb") as dest:
            src.seek(1 << 20)
            for _ in range(64):
                dest.write(src.read(1 << 20))
        if kind == "exfat":
            subprocess.run(["fsck.exfat", "-n", volume], check=True)
        else:
            subprocess.run(["ntfsfix", "-n", volume], check=True)
            subprocess.run(["ntfsresize", "-fi", volume], check=True)
            assert subprocess.check_output(["ntfscat", volume, "/Docs/proof.txt"]) == b"portable\n"
            source = build / "rootfs/apps/diskman.app/main.elf"
            assert subprocess.check_output(["ntfscat", volume, "/large"]) == source.read_bytes()
            adapter = build / "tests/disk"
            # A Ciel boot marker alone is not sufficient: reject a changed
            # Windows log, allocated system/user clusters or corrupt redo log.
            for offset in (8192 * 4096, 2153 * 4096 + 250, 2153 * 4096 + 2020, 2000 * 4096):
                copy = Path(tmp) / "modified.img"
                shutil.copyfile(volume, copy)
                with copy.open("r+b") as f:
                    f.seek(offset)
                    changed = f.read(1)[0] ^ 1
                    f.seek(offset)
                    f.write(bytes([changed]))
                    f.seek(0)
                    before = hashlib.file_digest(f, "sha256").digest()
                subprocess.run([adapter, copy, "512", "refuse-write"], check=True)
                with copy.open("rb") as f:
                    assert before == hashlib.file_digest(f, "sha256").digest()
                copy.unlink()
            for barrier in range(1, 7):
                copy = Path(tmp) / f"cut{barrier}.img"
                shutil.copyfile(volume, copy)
                assert subprocess.run([adapter, copy, "512", f"cut-{barrier}"]).returncode == 42
                subprocess.run([adapter, copy, "512", f"replay-{int(barrier >= 2)}"], check=True)
                subprocess.run(["ntfsresize", "-fi", copy], check=True, stdout=subprocess.DEVNULL)
                copy.unlink()
            subprocess.run([adapter, volume, "512", "write"], check=True)
            subtree = "/Demo Folder/Long shared name.txt"
            data = subprocess.check_output(["ntfscat", volume, subtree])
            assert data[1021:1028] == b"changed" and len(data) == 270 * 1024 + 123
            subprocess.run(["ntfsresize", "-fi", volume], check=True)
        vm = Ciel(str(build / "ciel.iso"), mem=8, verbose=False)
        try:
            vm.start([volume])
            vm.select_boot_mode("text")
            assert vm.wait_for_serial("text console ready")
            assert "portable" in vm.run_program("cat", args="/volumes/EXTERNAL/Docs/proof.txt")
        finally:
            vm.stop()
            vm.cleanup()
        print(f"8 MiB: {kind} format, write, offline check and reboot: OK")


def run(build):
    portable(build, "exfat")
    if all(shutil.which(t) for t in ("ntfsfix", "ntfsresize", "ntfscat")):
        portable(build, "ntfs")
    gpt(build)
    formats(build)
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
            for key in ("tab", "tab", "tab", "tab", "spc"):
                vm.key(key)  # Opt out of automatic mounting to test manual mount.
            vm.key("ret")
            # A full scan consumes input until publication. Wait for the
            # actual partition rather than assuming a particular ATA speed.
            deadline = time.monotonic() + 20
            with disk.open("rb", buffering=0) as f:
                while True:
                    f.seek(446)
                    if struct.unpack("<4xB3xII", f.read(16)) == (4, 2048, 11 * 2048):
                        break
                    assert time.monotonic() < deadline, vm.serial()[start:]
                    time.sleep(.1)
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
