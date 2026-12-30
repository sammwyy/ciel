"""Install Boot + a shared root, boot without a CD and update from Live."""
from contextlib import contextmanager
import json
from pathlib import Path
import secrets
import struct
import subprocess
import sys
import tempfile

from diskman_test import start_manager
from qemu_test import Ciel


@contextmanager
def boot(disk, iso=None, *, usb=False, desktop=False, sd=None, setup=None, password=None,
         spanish=False, attached_cd=None):
    vm = Ciel(str(iso), mem=8, verbose=False)
    try:
        stick = ["-device", "qemu-xhci,id=host", "-drive",
                 f"if=none,file={disk},format=raw,id=stick",
                 "-device", "usb-storage,bus=host.0,drive=stick"]
        if iso:
            if usb:
                vm.start(extra=["-boot", "d", *stick])
            else:
                vm.start([disk])
        else:
            drive = ["-drive", f"file={disk},format=raw,if=ide"]
            if attached_cd:
                drive += ["-cdrom", str(attached_cd), "-boot", "c"]
            if usb:
                drive = [*stick[:-1], stick[-1] + ",bootindex=1"]
            if sd:
                drive += ["-device", "sdhci-pci", "-drive", f"if=none,id=sd,file={sd},format=raw",
                          "-device", "sd-card,drive=sd"]
            vm.launch(["qemu-system-i386", "-m", "8", "-display", "none", "-no-reboot",
                       "-serial", "file:" + vm.serial_path, "-qmp",
                       f"tcp:127.0.0.1:{vm.qmp_port},server,nowait", *drive])
        vm.select_boot_mode("vbe" if desktop else "text")
        if setup:
            if not desktop:
                assert vm.wait_for_serial("[setup] keyboard prompt", 15)
                vm.line("es" if spanish else "")
            assert vm.wait_for_serial("[setup] administrator prompt", 15)
            assert "demo password" not in vm.serial() and "spawned pid" not in vm.serial()
            if desktop:
                if spanish:
                    for key in ("f2", "down", "ret"):
                        vm.key(key)
                vm.type("alex\nabc\nabc\n")
                assert vm.wait_for_serial("[setup] invalid input", 5)
            vm.type(f"alex\n{setup}\n{setup}\n")
            assert vm.wait_for_serial("[setup] administrator created", 60)
            assert setup not in vm.serial() and "[login]" not in vm.serial()
        if password:
            assert vm.wait_for_serial("[login] user prompt", 15)
            assert "[setup]" not in vm.serial() and "demo password" not in vm.serial()
            vm.type(f"alex\n{password}\n")
            assert vm.wait_for_serial("[login] authenticated uid=1000", 60)
            assert password not in vm.serial()
        if desktop:
            assert vm.wait_for_serial("desktop starting", 15)
            vm.key("ctrl", "alt", "t")
            assert vm.wait_for_serial("shell.elf:", 5)
        else:
            assert vm.wait_for_serial("text console ready", 15)
        yield vm
        vm.line("shutdown")
        assert vm.proc.wait(timeout=15) == 0
    except Exception:
        print(vm.serial()[-2400:])
        raise
    finally:
        vm.stop()
        vm.cleanup()


def check_boot(disk, iso):
    content = iso.read_bytes()
    lba, = struct.unpack_from("<I", content, 392)
    size, = struct.unpack_from("<I", content, lba * 512 + 16)
    start, count = struct.unpack_from("<II", disk, 454)
    assert start == 64 and count == 2048 - start and size <= count * 512
    assert disk[start * 512: start * 512 + size] == content[lba * 512:lba * 512 + size]
    assert disk[450] == 0xda and disk[466] == 0x83 and not any(disk[478:510])
    assert struct.unpack_from("<II", disk, 470) == (2048, 63 * 2048)


def read_file(volume, path):
    return subprocess.check_output(["debugfs", "-R", "cat " + path, volume])


def mounted_target(build, tmp):
    disk = tmp / "mounted.img"
    mbr = bytearray(512)
    mbr[510:] = b"\x55\xaa"
    with disk.open("xb") as f:
        for i, label in enumerate(("LEFT", "RIGHT")):
            part = tmp / (label + ".fat")
            subprocess.run(["mkfs.fat", "-C", "-F16", "-n", label, part, "32768"], check=True)
            subprocess.run(["mcopy", "-i", part, "-", "::KEEP.TXT"], input=label.encode(), check=True)
            start = 2048 + i * 65536
            struct.pack_into("<4xB3xII", mbr, 446 + 16*i, 6, start, 65536)
            f.seek(start * 512)
            f.write(part.read_bytes())
        f.seek(0)
        f.write(mbr)

    def attempt(vm, confirmation, status):
        start = start_manager(vm, "installer ata0 mbr ext2")
        vm.line(confirmation)
        assert vm.wait_for_serial(f"ring 3 exit status {status}", 60, start)
        return vm.serial()[start:]

    def intact(vm):
        for label in ("LEFT", "RIGHT"):
            vm.start_jobs(f"cat /volumes/{label}/KEEP.TXT", "ring 3 exit status 0")

    before = disk.read_bytes()
    with boot(disk, tmp / "damaged.iso") as vm:
        assert "checksum" in attempt(vm, "ata0", 1)
        intact(vm)
    assert disk.read_bytes() == before
    with boot(disk, build / "ciel-test.iso") as vm:
        attempt(vm, "ata1", 1)
        intact(vm)
        pid, = vm.start_jobs("run /tests/spin.elf < /volumes/RIGHT/KEEP.TXT &", "spinner started")
        assert "Disk in use" in attempt(vm, "ata0", 1)
        intact(vm)
        assert disk.read_bytes() == before
        vm.kill_job(pid)
        assert "install complete on ata0" in attempt(vm, "ata0", 0)
    with boot(disk, setup=secrets.token_hex(8)) as vm:
        assert "via ata0p2 (ext2," in vm.serial()
    print("8 MiB: mounted target, bad ISO, cancellation, open file, unmount and install: OK")


def reinstall(build, tmp):
    """A previous system is private, but replaceable from a separate Live CD."""
    disk = tmp / "reinstall.img"
    with disk.open("xb") as f:
        f.truncate(2 << 30)
    with boot(disk, build / "ciel.iso") as vm:
        pos = start_manager(vm, "installer ata0 mbr ext2")
        vm.line("ata0")
        assert vm.wait_for_serial("install complete on ata0", 150, pos)
    password = secrets.token_hex(8)
    with boot(disk, desktop=True, setup=password, attached_cd=build / "ciel.iso") as vm:
        assert "via ata0p2" in vm.serial()
        assert "firmware framebuffer 640x480" in vm.serial() and "atapi2" in vm.serial()
        pos = start_manager(vm, "installer ata0 mbr ext2")
        assert vm.wait_for_serial("ring 3 exit status 1", 5, pos)
        pos = start_manager(vm, "diskman remove-ciel ata0")
        assert vm.wait_for_serial("ring 3 exit status 1", 5, pos)
    with boot(disk, tmp / "damaged.iso") as vm:
        pos = start_manager(vm, "installer ata0 mbr ext2")
        vm.line("ata0")
        assert vm.wait_for_serial("checksum", 60, pos)
    with boot(disk, password=password) as vm:
        assert "persistent profile active" in vm.serial()
    with boot(disk, build / "ciel-test.iso") as vm:
        pos = start_manager(vm, "installer atapi2 mbr ext2")
        assert vm.wait_for_serial("ring 3 exit status 1", 5, pos)
        pos = start_manager(vm, "installer ata0 mbr ext2")
        vm.line("ata1")
        assert vm.wait_for_serial("ring 3 exit status 1", 5, pos)
        assert "Erases Ciel" in vm.serial()[pos:]
        pos = start_manager(vm, "installer ata0 mbr ext2")
        vm.line("ata0")
        assert vm.wait_for_serial("install complete on ata0", 150, pos)
    with boot(disk, desktop=True, setup=secrets.token_hex(8)) as vm:
        assert "via ata0p2" in vm.serial()
    # Keep the boot loader and the Live CD intact, but mismatch the UUID
    # on the installed root. The kernel must not fall back to the CD.
    with disk.open("r+b") as f:
        f.seek((1 << 20) + 1024 + 104)
        f.write(bytes(16))
    with boot(disk, attached_cd=build / "ciel-test.iso") as vm:
        assert "Installed root damaged" in vm.serial()
        assert "[setup]" not in vm.serial() and "[login]" not in vm.serial()
    with boot(disk, build / "ciel.iso") as vm:
        pos = start_manager(vm, "diskman remove-ciel ata0")
        vm.line("atapi2")
        assert vm.wait_for_serial("ring 3 exit status 1", 5, pos)
        with disk.open("rb") as f:
            assert f.read(392)[384:] == b"CIELHD01"
        pos = start_manager(vm, "diskman remove-ciel ata0")
        vm.line("ata0")
        assert vm.wait_for_serial("ring 3 exit status 0", 20, pos)
        pos = start_manager(vm, "diskman create ata0 64 REUSED ext2 quick")
        vm.line("ata0")
        assert vm.wait_for_serial("ring 3 exit status 0", 15, pos)
    with boot(disk, build / "ciel.iso") as vm:
        assert "at /volumes/REUSED" in vm.serial()
    print("8 MiB: 2 GiB reinstall, protected active media, bad UUID and disk reuse: OK")


def main(build):
    with tempfile.TemporaryDirectory() as tmp:
        disk = Path(tmp) / "target.img"
        with disk.open("xb") as f:
            f.truncate(64 << 20)
        live, newer = build / "ciel.iso", build / "ciel-test.iso"
        with boot(disk, live, desktop=True) as vm:
            # Approval in an idle window must not reserve any disk.
            start_manager(vm, "diskman")
            at = len(vm.serial())
            vm.key("ctrl", "alt", "t")
            assert vm.wait_for_serial("shell.elf:", 8, at)
            start = start_manager(vm, "installer")
            vm.key("ret")
            vm.line("ata0")
            assert vm.wait_for_serial("install complete on ata0", 60, start)
            vm.key("ret")
            assert vm.wait_for_serial("ring 3 exit status 0", 5, start)
        password = secrets.token_hex(8)
        profile = Path(tmp) / "profile.img"
        profile.write_bytes(disk.read_bytes()[1 << 20:])
        for member in ("system/bin/shell.elf", "apps/terminal.app/main.elf", "system/registry/drivers.idx"):
            assert read_file(profile, "/" + member) == (build / "rootfs" / member).read_bytes()
        for path in ("/", "/users"):
            listing = subprocess.check_output(["debugfs", "-R", f"ls -p {path}", profile])
            assert b"sammy" not in listing and b".ciel-auth" not in listing and b".ciel-accounts" not in listing
        with boot(disk, desktop=True, setup=password) as vm:
            assert "via ata0p2 (ext2, read-only)" in vm.serial()
            assert "persistent profile active" in vm.serial()
            vm.start_jobs("echo survive-upgrade > documents/proof", "ring 3 exit status 0")
        before = disk.read_bytes()
        check_boot(before, live)
        profile.write_bytes(before[1 << 20:])
        auth = read_file(profile, "/.ciel-auth")
        assert len(auth) == 52
        subprocess.run(["e2fsck", "-fn", profile], check=True)
        for path, mode in (("/.ciel-auth", b"0600"), ("/users/alex", b"0700")):
            assert mode in subprocess.check_output(["debugfs", "-R", f"stat {path}", profile])

        # Alter padding, not a file needed to boot or launch Updater.
        bad = Path(tmp) / "damaged.iso"
        damaged = bytearray(newer.read_bytes())
        damaged[-1] ^= 1
        bad.write_bytes(damaged)
        with boot(disk, bad) as vm:
            start = start_manager(vm, "updater ata0")
            vm.line("ata0")
            assert vm.wait_for_serial("ring 3 exit status 1", 45, start)
        assert disk.read_bytes() == before
        del damaged
        mounted_target(build, Path(tmp))
        reinstall(build, Path(tmp))

        with boot(disk, newer) as vm:
            start = start_manager(vm, "updater ata0")
            vm.line("ata0")
            assert vm.wait_for_serial("ring 3 exit status 0", 45, start)
        after = disk.read_bytes()
        check_boot(after, newer)
        assert before[446:512] == after[446:512] and before[396:428] == after[396:428]
        profile.write_bytes(after[1 << 20:])
        subprocess.run(["e2fsck", "-fn", profile], check=True)
        assert read_file(profile, "/.ciel-auth") == auth
        assert read_file(profile, "/system/live.id") == newer.read_bytes()[352:384]
        assert read_file(profile, "/users/alex/documents/proof").strip() == b"survive-upgrade"
        with boot(disk, usb=True, password=password) as vm:
            assert "via usb0p2 (ext2, read-only)" in vm.serial()
            assert "survive-upgrade" in vm.run_program("cat", args="documents/proof")
            vm.run_program("hello", status=17)
        print("8 MiB: Boot + EXT2, rejected bad ISO, in-place update and USB boot: OK")

        # A Live stick must not itself be offered for formatting. Exercise
        # the separate SDHCI target without relying on SD support in BIOS.
        stick, sd = Path(tmp) / "live.img", Path(tmp) / "sd.img"
        stick.write_bytes(live.read_bytes())
        with sd.open("xb") as f:
            f.truncate(64 << 20)
        with boot(stick, usb=True, sd=sd) as vm:
            assert "via usb0 (iso9660, read-only)" in vm.serial()
            start = start_manager(vm, "installer usb0")
            assert vm.wait_for_serial("ring 3 exit status 1", 5, start)
            start = start_manager(vm, "installer sd0 mbr ext2")
            vm.line("sd1")
            assert vm.wait_for_serial("ring 3 exit status 1", 5, start)
            with sd.open("rb") as f:
                assert not any(f.read(512))
            start = start_manager(vm, "installer sd0")
            vm.line("bios")
            vm.line("mbr")
            vm.line("ext2")
            vm.line("sd0")
            assert vm.wait_for_serial("ring 3 exit status 0", 60, start)
        assert stick.read_bytes() == live.read_bytes()
        check_boot(sd.read_bytes(), live)
        with boot(sd, setup=password) as vm:
            assert "persistent profile active" in vm.serial()
        print("8 MiB: raw Live USB, target confirmation, SD layout and first boot: OK")

        # The backup GPT is beyond the READ/WRITE(10) addressing limit.
        external = Path(tmp) / "external.img"
        with external.open("xb") as f:
            f.truncate(3 << 40)
        with boot(external, live, usb=True) as vm:
            start = start_manager(vm, "diskman create usb0 16 WORK ext2 quick gpt")
            vm.line("usb0")
            assert vm.wait_for_serial("ring 3 exit status 0", 15, start)
        with external.open("rb") as f:
            f.seek(-512, 2)
            assert f.read(8) == b"EFI PART"
        print("8 MiB: 3 TiB USB, GPT backup beyond 2 TiB: OK")
        choices(build, Path(tmp))
        portable_root(build, Path(tmp), "exfat")
        portable_root(build, Path(tmp), "ntfs")


def portable_root(build, tmp, fs):
    disk = tmp / (fs + ".img")
    with disk.open("xb") as f:
        f.truncate(128 << 20)
    with boot(disk, build / "ciel.iso") as vm:
        start = start_manager(vm, f"installer ata0 gpt {fs}")
        vm.line("ata0")
        assert vm.wait_for_serial("install complete on ata0", 150, start)
    password = secrets.token_hex(8)
    with boot(disk, desktop=True, setup=password) as vm:
        vm.start_jobs("echo keepme > documents/proof", "ring 3 exit status 0")
        vm.start_jobs("settings keyboard", "'Keyboard'")
        start = len(vm.serial())
        vm.key("2")
        vm.key("ret")
        assert vm.wait_for_serial("ring 3 exit status 0", 10, start)
        assert "save failed" not in vm.serial()
    with boot(disk, build / "ciel-test.iso") as vm:
        start = start_manager(vm, "updater ata0")
        vm.line("ata0")
        assert vm.wait_for_serial("update complete on ata0", 150, start)
    with boot(disk, password=password) as vm:
        # The restored Spanish layout maps Shift+7 to slash.
        assert f"via ata0p2 ({fs}," in vm.serial()
        start = len(vm.serial())
        vm.line("cat documents&proof")
        assert vm.wait_for_serial("keepme", 10, start)
    root = tmp / "root.img"
    root.write_bytes(disk.read_bytes()[1 << 20:127 << 20])
    if fs == "ntfs":
        subprocess.run(["ntfsresize", "-fi", root], check=True, stdout=subprocess.DEVNULL)
        for path in ("tests/hello.elf", "apps/terminal.app/main.elf"):
            actual = subprocess.check_output(["ntfscat", root, "/" + path])
            assert actual == (build / "rootfs" / path).read_bytes()
    else:
        subprocess.run(["fsck.exfat", "-n", root], check=True)
    print(f"8 MiB: GPT + {fs}, projected home, staged settings, update and reboot: OK")


def choices(build, tmp):
    for fs, table in (("ext4", "gpt"), ("fat32", "mbr"), ("fat16", "gpt")):
        disk = tmp / (fs + ".img")
        with disk.open("xb") as f:
            f.truncate(64 << 20)
        gui = fs == "ext4"
        with boot(disk, build / "ciel.iso", desktop=gui) as vm:
            if gui:
                start = start_manager(vm, "installer")
                vm.key("t")
                vm.key("f")
                vm.key("ret")
            else:
                if fs == "fat32":
                    for option in ("mbr ntfs", "mbr ext4 uefi"):
                        start = start_manager(vm, "installer ata0 " + option)
                        assert vm.wait_for_serial("ring 3 exit status 1", 5, start)
                    assert not any(disk.read_bytes())
                start = start_manager(vm, f"installer ata0 {table} {fs} bios")
            vm.line("ata0")
            assert vm.wait_for_serial("install complete on ata0", 120, start)
            if gui:
                vm.key("ret")
            assert vm.wait_for_serial("ring 3 exit status 0", 5, start)
        layout = json.loads(subprocess.check_output(["sfdisk", "--json", disk]))["partitiontable"]
        assert layout["label"] == ("dos" if table == "mbr" else "gpt")
        loader, root = layout["partitions"]
        assert loader["start"] == 64 and root["start"] == 2048
        # The physical Shift+2 key produces different passwords on US and ES.
        password = secrets.token_hex(8) + "@"
        with boot(disk, desktop=gui, setup=password, spanish=True) as vm:
            assert "persistent profile active" in vm.serial()
        with boot(disk, build / "ciel-test.iso") as vm:
            start = start_manager(vm, "updater ata0")
            vm.line("ata0")
            assert vm.wait_for_serial("ring 3 exit status 0", 120, start)
        with boot(disk, password=password) as vm:
            assert "via ata0p2" in vm.serial()
        image = tmp / "root.img"
        image.write_bytes(disk.read_bytes()[1 << 20:][:root["size"] * 512])
        if fs == "ext4":
            subprocess.run(["e2fsck", "-fn", image], check=True)
            assert read_file(image, "/.ciel-keyboard") == b"ES"
            assert b"keyboard=1\n" in read_file(image, "/users/alex/.config/desktop.conf")
        else:
            subprocess.run(["fsck.fat", "-n", image], check=True)
            assert subprocess.check_output(["mtype", "-i", image, "::/.ciel-keyboard"]) == b"ES"
        print(f"8 MiB: {table} + {fs}, ES setup, update, login and filesystem check: OK")


def large(build):
    """Optional slow path: actual IDE LBA48 writes and USB READ CAPACITY(16)."""
    with tempfile.TemporaryDirectory() as tmp:
        disk = Path(tmp) / "large.img"
        with disk.open("xb") as f:
            f.truncate(4 << 40)
        with boot(disk, build / "ciel.iso") as vm:
            start = start_manager(vm, "installer ata0 gpt ext2")
            vm.line("ata0")
            assert vm.wait_for_serial("ring 3 exit status 0", 900, start)
        table = json.loads(subprocess.check_output(["sfdisk", "--json", disk]))["partitiontable"]
        assert table["label"] == "gpt"
        loader, data = table["partitions"]
        assert loader["start"] == 64 and loader["size"] == 2048 - 64
        assert data["start"] == 2048 and data["size"] == (4194304 - 2) * 2048
        with disk.open("rb") as f:
            base = data["start"] * 512
            f.seek(base + 1024 + 4)
            blocks, = struct.unpack("<I", f.read(4))
            assert blocks * 8 == data["size"]
            group = (blocks - 1) // 32768
            f.seek(base + 4096 + group * 32)
            bitmap, = struct.unpack("<I", f.read(4))
            assert bitmap >= group * 32768
            f.seek(base + bitmap * 4096)
            assert f.read(1) == b"\xff"
        password = secrets.token_hex(8)
        # SeaBIOS cannot read sector zero of a 4 TiB USB target. Boot
        # via IDE and exercise the kernel's USB path from the newer CD.
        with boot(disk, setup=password) as vm:
            assert "via ata0p2" in vm.serial()
            vm.start_jobs("echo large-disk > documents/proof", "ring 3 exit status 0")
        with boot(disk, build / "ciel-test.iso", usb=True) as vm:
            start = start_manager(vm, "updater usb0")
            vm.line("usb0")
            assert vm.wait_for_serial("ring 3 exit status 0", 120, start)
        with boot(disk, password=password) as vm:
            assert "via ata0p2" in vm.serial()
            assert "large-disk" in vm.run_program("cat", args="documents/proof")
        print("4 TiB: LBA48, GPT, final EXT2 group, IDE boot and USB update: OK")


if __name__ == "__main__":
    (large if "--large" in sys.argv else main)(Path(sys.argv[1]))
