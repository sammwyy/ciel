"""Exercise disk reads in ring 3, using only freshly created test images."""
import argparse
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import os
import shutil
from pathlib import Path
import subprocess
import tempfile
import threading
import time
import uuid

from qemu_test import Ciel
from diskman_test import start_manager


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
    # Reuse the same FAT16 bytes, without the IDE disk as a fallback. These
    # sizes place the used ring on different pages of the legacy queue.
    for size in (8, 1024):
        vm = Ciel(iso, mem=8, verbose=False)
        try:
            vm.start(extra=("-boot", "d", "-drive",
                            f"file={disks[0]},if=none,id=fat,format=raw,readonly=on",
                            "-device", f"virtio-blk-pci,drive=fat,disable-modern=on,queue-size={size}"))
            vm.select_boot_mode("text")
            assert vm.wait_for_serial("[tty] text console ready"), vm.serial()
            assert f"virtio0 ready: queue={size} " in vm.serial(), vm.serial()
            log = vm.run_program("cat", args="/volumes/VOL16/VALUE.TXT")
            assert "disk-16-payload" in log, log
        finally:
            vm.stop()
            vm.cleanup()
    print("8 MiB: FAT16 on legacy VirtIO queues of 8 and 1024 entries: OK")
    vm = Ciel(iso, mem=8, verbose=False)
    try:
        # Q35 routes both the boot CD and the data disk through ICH9 AHCI.
        vm.start([disks[0]], extra=("-machine", "q35"))
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("text console ready", 15), vm.serial()
        assert "[ahci]" in vm.serial() and "ATAPI:" in vm.serial(), vm.serial()
        assert "disk-16-payload" in vm.run_program("cat", args="/volumes/VOL16/VALUE.TXT")
    finally:
        vm.stop()
        vm.cleanup()
    print("8 MiB: Q35 AHCI Live CD and FAT16: OK")


def ntfs(iso, work):
    if not all(shutil.which(tool) for tool in ("mkfs.ntfs", "ntfscp")):
        print("NTFS test skipped: install ntfs-3g tools")
        return
    disk = work / "ntfs.img"
    with disk.open("xb") as f:
        f.truncate(32 << 20)
    subprocess.run(["mkfs.ntfs", "-FQ", "-L", "SHARED", disk], check=True)
    for name, content in (("Short.txt", "resident-payload"), ("Long.txt", "a" * 8192 + "run-list-end")):
        src = work / name
        src.write_text(content + "\n")
        subprocess.run(["ntfscp", disk, src, "/" + name], check=True)
    with disk.open("rb") as f:
        before = hashlib.file_digest(f, "sha256").digest()
    vm = Ciel(iso, mem=8, verbose=False)
    try:
        vm.start([disk])
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("text console ready", 15)
        assert "[disk] ntfs ata0" in vm.serial(), vm.serial()[-1400:]
        assert "resident-payload" in vm.run_program("cat", args="/volumes/SHARED/short.txt")
        assert "run-list-end" in vm.run_program("cat", args="/volumes/SHARED/Long.txt")
        start = start_manager(vm, "diskman rw ata0")
        assert vm.wait_for_serial("ring 3 exit status 1", 5, start)
        vm.line("shutdown")
        assert vm.proc.wait(timeout=15) == 0
    finally:
        vm.stop()
        vm.cleanup()
    with disk.open("rb") as f:
        assert before == hashlib.file_digest(f, "sha256").digest()
    print("8 MiB: NTFS resident and allocated data, rejected writes and unchanged image: OK")


def removable(iso, work):
    disk = fat_image(work, 16)
    proof = work / "PROOF.TXT"
    proof.write_text("optical-data\n")
    optical = work / "media.iso"
    subprocess.run(["xorriso", "-as", "mkisofs", "-quiet", "-V", "OPTICAL",
                    "-o", optical, proof], check=True)
    dvd = work / "dvd.udf"
    subprocess.run(["genisoimage", "-quiet", "-udf", "-V", "DVD", "-o", dvd, proof], check=True)
    for machine in ("pc", "q35"):
        vm = Ciel(iso, mem=8, verbose=False)
        try:
            vm.start(extra=["-boot", "d", "-machine", machine,
                            "-drive", "if=ide,index=3,media=cdrom,id=tray",
                            "-device", "sdhci-pci", "-drive", f"if=none,id=sd,file={disk},format=raw",
                            "-device", "sd-card,drive=sd"])
            vm.select_boot_mode("text")
            assert vm.wait_for_serial("text console ready", 15)
            assert "disk-16-payload" in vm.run_program("cat", args="/volumes/VOL16/VALUE.TXT")
            if machine == "pc":
                start_manager(vm, "diskman rw sd0")
                vm.start_jobs("cp /volumes/VOL16/VALUE.TXT /volumes/VOL16/COPY.TXT", "ring 3 exit status 0")
                start_manager(vm, "diskman unmount sd0")
            vm.cmd("blockdev-change-medium", device="tray", filename=str(optical), format="raw")
            assert vm.wait_for_serial("[media] Mount ", 6)
            time.sleep(.5)
            vm.key("ctrl", "ret")
            assert vm.wait_for_serial("/volumes/OPTICAL", 6)
            assert "optical-data" in vm.run_program("cat", args="/volumes/OPTICAL/PROOF.TXT")
            start_manager(vm, "diskman media ro")
            vm.cmd("eject", device="tray")
            time.sleep(1)
            start = len(vm.serial())
            vm.cmd("blockdev-change-medium", device="tray", filename=str(dvd), format="raw")
            assert vm.wait_for_serial("[disk] udf ", 8, start), vm.serial()[start:]
            assert "optical-data" in vm.run_program("cat", args=f"/volumes/DVD/{proof.name}")
            start_manager(vm, "diskman media ignore")
            vm.cmd("eject", device="tray")
            vm.cmd("eject", device="sd")
            time.sleep(1)
            start = len(vm.serial())
            vm.start_jobs("diskman list", "ring 3 exit status 0")
            assert "sd0 " not in vm.serial()[start:] and "/volumes/OPTICAL" not in vm.serial()[start:]
            for device, path in (("sd", disk), ("tray", optical)):
                start = len(vm.serial())
                vm.cmd("blockdev-change-medium", device=device, filename=str(path), format="raw")
                assert vm.wait_for_serial("Left unmounted", 6, start)
                assert "[media] Mount " not in vm.serial()[start:]
            start_manager(vm, "diskman mount sd0")
            assert "disk-16-payload" in vm.run_program("cat", args="/volumes/VOL16/COPY.TXT")
            vm.line("shutdown")
            assert vm.proc.wait(timeout=15) == 0
        except Exception:
            print(vm.serial()[-1700:])
            raise
        finally:
            vm.stop()
            vm.cleanup()
        assert subprocess.check_output(["mtype", "-i", disk, "::COPY.TXT"]) == b"disk-16-payload\n"
    subprocess.run(["fsck.fat", "-n", disk], check=True)
    print("8 MiB: SDHCI writeback, IDE and AHCI disc changes, ignore policy and remount: OK")


def check_root(work, build):
    tree = work / "system-tree"
    identity = str(uuid.uuid4())
    for name in (build / "live.list").read_text().splitlines():
        (tree / name).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(build / "rootfs" / name, tree / name)
    (tree / "system/proof").write_text("selected-ext2-root\n")
    disk = work / "root.img"
    with disk.open("xb") as image:
        image.truncate(16 << 20)
    subprocess.run(["mkfs.ext2", "-q", "-O", "none,filetype,large_file",
                    "-U", identity, "-d", tree, disk], check=True)
    iso = work / "root.iso"
    subprocess.run(["python3", "boot/bios/build_image.py", build / "ciel.elf",
                    build / "live.list", "boot/bios/loader.asm", work / "root-boot.img",
                    "--root", identity, "--iso", iso], check=True)
    vm = Ciel(str(iso), mem=8, verbose=False)
    try:
        vm.start([disk])
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("text console ready"), vm.serial()
        root = f"[root] root=UUID={uuid.UUID(identity).hex} via "
        assert any(line.startswith(root) and line.endswith("(ext2, read-only)")
                   for line in vm.serial().splitlines()), vm.serial()
        assert "selected-ext2-root" in vm.run_program("cat", args="/system/proof")
    finally:
        vm.stop()
        vm.cleanup()
    print("BIOS CD boot with independent read-only EXT2 system root: OK")


def download_to_home(vm):
    # More than the free RAM on this guest, with a partial final sector.
    payload = bytes(range(256)) * 16384 + b"end"

    class Download(BaseHTTPRequestHandler):
        def do_GET(self):
            self.send_response(200)
            self.send_header("Content-Length", str(len(payload)))
            self.end_headers()
            self.wfile.write(payload)

    with ThreadingHTTPServer(("127.0.0.1", 0), Download) as server:
        threading.Thread(target=server.serve_forever, daemon=True).start()
        try:
            url = f"http://10.0.2.2:{server.server_port}/large.bin"
            start = len(vm.serial())
            vm.line(f"wget -q {url}")
            assert vm.wait_for_serial("exit netutils.elf:", 120, start), vm.serial()[start:]
            assert "ring 3 exit status 0\n" in vm.serial()[start:], vm.serial()[start:]
            vm.start_jobs(f"curl -s -o large.bin {url}", "ring 3 exit status 1\n")
        finally:
            server.shutdown()
    return payload


def check_profile(work, build):
    disk = work / "data.img"
    identity = subprocess.check_output(["python3", "tools/create_data.py", disk, "--live"],
                                       text=True).strip()
    image, iso = work / "data-boot.img", work / "data.iso"
    subprocess.run(["python3", "boot/bios/build_image.py", build / "ciel-test.elf",
                    build / "test.list", "boot/bios/loader.asm", image,
                    "--data-uuid", identity, "--iso", iso], check=True)
    for transport in ("ata", "ahci", "virtio"):
        vm = Ciel(str(iso), mem=8, verbose=False)
        try:
            if transport == "virtio":
                vm.start(virtio=disk, extra=("-netdev", "user,id=lan", "-device", "e1000,netdev=lan"))
            else:
                vm.start([disk], extra=("-machine", "q35") if transport == "ahci" else ())
            vm.select_boot_mode("text")
            assert vm.wait_for_serial("[tty] text console ready"), vm.serial()
            assert "persistent profile active" in vm.serial(), vm.serial()
            if transport == "ata":
                vm.run_program("bundleprobe")
            vm.run_program("profileprobe", args="init" if transport == "ata" else "")
            if transport == "ahci":
                vm.line("echo from-sata > /data/transport && sync")
            if transport != "ata":
                assert "from-sata" in vm.run_program("cat", args="/data/transport")
            pids = vm.start_jobs("alpha", "ring 3 exit status 27\n")
            assert len(pids) == 2, vm.serial()
            if transport == "virtio":
                assert vm.wait_for_serial("(DHCP)", 8), vm.serial()
                payload = download_to_home(vm)
            vm.line("shutdown")
            assert vm.proc.wait(timeout=10) == 0
        finally:
            vm.stop()
            vm.cleanup()
        subprocess.run(["e2fsck", "-fn", disk], check=True)
    saved = subprocess.check_output(["debugfs", "-R", "cat /users/sammy/large.bin", disk])
    assert saved == payload, len(saved)
    print("8 MiB: staged HTTP download to EXT2, no overwrite and exact bytes after shutdown: OK")
    print("8 MiB: ATA, AHCI and VirtIO reboot, persistent profile and private libraries: OK")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--iso", default="build/ciel-test.iso")
    parser.add_argument("--production", default="build/ciel.iso")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        check_launcher(args.production, Path(tmp))
        check_reads(args.iso, Path(tmp))
    with tempfile.TemporaryDirectory() as tmp:
        ntfs(args.iso, Path(tmp))
        removable(args.iso, Path(tmp))
        check_root(Path(tmp), Path(args.production).parent)
        check_profile(Path(tmp), Path(args.iso).parent)
