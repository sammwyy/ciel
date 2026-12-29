"""Boot the hybrid CD and a USB stick with x64 OVMF, without a CSM."""
from contextlib import contextmanager
import os
from pathlib import Path
import sys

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


def run(build):
    for usb in (False, True):
        with boot(build / "ciel.iso", usb=usb) as vm:
            desktop(vm)
            assert "root=live:" in vm.serial()
        print("OVMF x64: Live", "USB" if usb else "CD", "login and desktop: OK")


if __name__ == "__main__":
    run(Path(sys.argv[1]))
