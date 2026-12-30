"""Boot the hybrid CD and a USB stick with x64 OVMF, without a CSM."""
from contextlib import contextmanager
import json
import os
from pathlib import Path
import secrets
import subprocess
import sys
import tempfile

from diskman_test import start_manager
from qemu_test import Ciel


@contextmanager
def boot(iso=None, disk=None, usb=False):
    firmware = os.environ.get("OVMF", "/usr/share/edk2/ovmf/OVMF.stateless.fd")
    vm = Ciel(str(iso), mem=128, verbose=False)
    cmd = ["qemu-system-x86_64", "-m", "128", "-bios", firmware, "-display", "none",
           "-no-reboot", "-serial", "file:" + vm.serial_path, "-qmp",
           f"tcp:127.0.0.1:{vm.qmp_port},server,nowait"]
    if usb:
        # Keep the xHCI MMIO BAR addressable by the 32-bit kernel.
        cmd += ["-fw_cfg", "name=opt/ovmf/X-PciMmio64Mb,string=0",
                "-device", "qemu-xhci,id=host", "-drive", f"file={iso},format=raw,if=none,id=live,readonly=on",
                "-device", "usb-storage,drive=live,bus=host.0,bootindex=1"]
    elif iso:
        cmd += ["-cdrom", str(iso), "-boot", "d"]
    if disk:
        cmd += ["-drive", f"file={disk},format=raw,if=ide,index=0"]
    try:
        vm.launch(cmd)
        assert vm.wait_for_serial("[boot] UEFI x64", 25)
        assert "firmware framebuffer" in vm.serial()
        if iso:
            assert vm.wait_for_serial("demo password prompt (graphics)", 25)
            vm.line("1234")
        yield vm
    except Exception:
        print(vm.serial()[-1800:])
        raise
    finally:
        vm.stop()
        vm.cleanup()


def desktop(vm):
    assert vm.wait_for_serial("[mem ] desktop:", 30)
    vm.key("ctrl", "alt", "t")
    assert vm.wait_for_serial("shell.elf:", 10)


def installed(build, tmp):
    disk = tmp / "uefi.img"
    with disk.open("xb") as f:
        f.truncate(128 << 20)
    password = secrets.token_hex(2)
    for update in (False, True):
        live = build / ("ciel-test.iso" if update else "ciel.iso")
        with boot(live, disk) as vm:
            desktop(vm)
            start = start_manager(vm, "updater ata0" if update else "installer")
            if not update:
                vm.key("b")
                vm.key("f")
                vm.key("ret")
            vm.line("ata0")
            action = "update" if update else "install"
            assert vm.wait_for_serial(action + " complete on ata0", 120, start)
            if not update:
                vm.key("ret")
            assert vm.wait_for_serial("ring 3 exit status 0", 10, start)
        table = json.loads(subprocess.check_output(["sfdisk", "--json", disk]))["partitiontable"]
        esp, root = table["partitions"]
        assert table["label"] == "gpt" and esp["type"].lower() == "c12a7328-f81f-11d2-ba4b-00a0c93ec93b"
        assert esp["start"] + esp["size"] == root["start"]
        image = tmp / "esp.img"
        with disk.open("rb") as f:
            f.seek(esp["start"] * 512)
            image.write_bytes(f.read(esp["size"] * 512))
        subprocess.run(["fsck.fat", "-n", image], check=True)
        kernel = subprocess.check_output(["mtype", "-i", image, "::CIEL.BIN"])
        assert kernel[512:] == live.with_name(live.stem + "-boot.img").read_bytes()[4096:]
        with boot(disk=disk) as vm:
            prompt = "[login] password prompt" if update else "[setup] administrator prompt"
            assert vm.wait_for_serial(prompt, 25)
            assert "root=disk:" in vm.serial() and "via ata0p2 (ext4," in vm.serial()
            if update:
                vm.line(password)
                assert vm.wait_for_serial("[login] authenticated uid=1000", 60)
            else:
                vm.type("alex\nabc\nabc\n")
                assert vm.wait_for_serial("[setup] invalid input", 5)
                vm.type(f"alex\n{password}\n{password}\n")
                assert vm.wait_for_serial("[setup] administrator created", 60)
            desktop(vm)
            if update:
                vm.start_jobs("cat documents/proof", "ring 3 exit status 0")
            else:
                vm.start_jobs("echo preserved > documents/proof", "ring 3 exit status 0")
            vm.line("shutdown")
            assert vm.proc.wait(timeout=20) == 0
        # A graphical terminal does not mirror stdout to the serial log.
        volume = tmp / "root.img"
        with disk.open("rb") as f:
            f.seek(root["start"] * 512)
            volume.write_bytes(f.read(root["size"] * 512))
        assert subprocess.check_output(["debugfs", "-R", "cat /users/alex/documents/proof", volume]) == b"preserved\n"
        print(f"OVMF x64: GPT + EXT4 {action}, ESP and disk-only boot: OK")


def run(build):
    for usb in (False, True):
        with boot(build / "ciel.iso", usb=usb) as vm:
            desktop(vm)
            assert "root=live:" in vm.serial()
        print("OVMF x64: Live", "USB" if usb else "CD", "login and desktop: OK")
    with tempfile.TemporaryDirectory() as tmp:
        installed(build, Path(tmp))


if __name__ == "__main__":
    run(Path(sys.argv[1]))
