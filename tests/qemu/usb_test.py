"""Use actual USB traffic for shell input and disposable FAT reads."""
from pathlib import Path
import sys
import tempfile

from qemu_test import Ciel
from storage_test import fat_image


def check(iso, controller, disk):
    vm = Ciel(iso, mem=8, verbose=False)
    try:
        vm.start(extra=["-device", controller + ",id=host", "-boot", "d",
                        "-device", "usb-kbd,bus=host.0,id=kbd,port=1",
                        "-drive", f"file={disk},format=raw,if=none,id=d,readonly=on",
                        "-device", "usb-storage,bus=host.0,drive=d,id=stick,port=2"])
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("text console ready", 15)
        assert "boot keyboard ready" in vm.serial() and "USB mass storage ready" in vm.serial()
        assert "disk-16-payload" in vm.run_program("cat", args="/volumes/VOL16/VALUE.TXT")
        vm.cmd("device_del", id="stick")
        assert vm.wait_for_serial("storage device removed", 5)
        vm.run_program("hello", status=17)
    except Exception:
        print(vm.serial()[-1850:])
        raise
    finally:
        vm.stop()
        vm.cleanup()
    print(controller, "keyboard and storage: OK")


def hid(iso, controller):
    vm = Ciel(iso, mem=8, verbose=False)
    try:
        vm.start(extra=["-machine", "i8042=off", "-device", controller + ",id=host",
                        "-device", "usb-kbd,bus=host.0,port=1",
                        "-device", "usb-mouse,bus=host.0,port=2"])
        assert vm.wait_for_serial("[mem ] desktop:"), vm.serial()
        vm.cmd("input-send-event", events=[{"type": "rel", "data": {"axis": "x", "value": 8}}])
        assert vm.wait_for_serial("relative pointer active", 5), vm.serial()
        vm.key("ctrl", "alt", "t")
        assert vm.wait_for_serial("[page] shell.elf", 5), vm.serial()
        vm.run_program("hello", status=17)
    finally:
        vm.stop()
        vm.cleanup()
    print(controller, "keyboard and pointer without PS/2: OK")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        image = fat_image(Path(tmp), 16)
        for model in sys.argv[2:] or ["piix3-usb-uhci", "usb-ehci", "qemu-xhci"]:
            check(sys.argv[1], model, image)
            hid(sys.argv[1], model)
