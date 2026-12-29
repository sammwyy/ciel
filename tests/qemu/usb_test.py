"""Use actual USB traffic for shell input and disposable FAT reads."""
from pathlib import Path
import subprocess
import sys
import tempfile
import time

from diskman_test import start_manager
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
                        "-device", "usb-kbd,bus=host.0,port=1,id=original",
                        "-device", "usb-mouse,bus=host.0,port=2"])
        assert vm.wait_for_serial("[mem ] desktop:"), vm.serial()
        vm.cmd("input-send-event", events=[{"type": "rel", "data": {"axis": "x", "value": 8}}])
        assert vm.wait_for_serial("relative pointer active", 5), vm.serial()
        vm.cmd("device_del", id="original")
        assert vm.wait_for_serial("HID device removed", 5), vm.serial()
        start = len(vm.serial())
        vm.cmd("device_add", driver="usb-kbd", bus="host.0", port="1", id="replacement")
        assert vm.wait_for_serial("boot keyboard ready", 5, start), vm.serial()
        vm.key("ctrl", "alt", "t")
        assert vm.wait_for_serial("[page] shell.elf", 5), vm.serial()
        vm.run_program("hello", status=17)
    finally:
        vm.stop()
        vm.cleanup()
    print(controller, "keyboard and pointer without PS/2: OK")


def hub(iso, controller, disk):
    vm = Ciel(iso, mem=8, verbose=False)
    try:
        vm.start(extra=["-machine", "i8042=off", "-device", controller + ",id=host",
                        "-device", "usb-hub,bus=host.0,id=hub,port=1",
                        "-device", "usb-kbd,bus=host.0,port=1.1,id=kbd",
                        "-device", "usb-mouse,bus=host.0,port=1.2,id=mouse",
                        "-drive", f"file={disk},format=raw,if=none,id=d,readonly=on",
                        "-device", "usb-storage,bus=host.0,port=1.3,drive=d,id=stick", "-boot", "d"])
        assert vm.wait_for_serial("[mem ] desktop:", 20), vm.serial()
        assert "full-speed hub" in vm.serial() and "USB mass storage ready" in vm.serial()
        vm.cmd("input-send-event", events=[{"type": "rel", "data": {"axis": "x", "value": 8}}])
        assert vm.wait_for_serial("relative pointer active", 5)
        vm.cmd("device_del", id="kbd")
        assert vm.wait_for_serial("HID device removed", 5)
        start = len(vm.serial())
        vm.cmd("device_add", driver="usb-kbd", bus="host.0", port="1.1", id="replacement")
        assert vm.wait_for_serial("boot keyboard ready", 5, start)
        vm.key("ctrl", "alt", "t")
        assert vm.wait_for_serial("[page] shell.elf", 5)
        vm.run_program("cat", args="/volumes/VOL16/VALUE.TXT")
        vm.cmd("device_del", id="hub")
        assert vm.wait_for_serial("storage device removed", 5)
        start = len(vm.serial())
        vm.cmd("device_add", driver="usb-kbd", bus="host.0", port="1", id="direct")
        assert vm.wait_for_serial("boot keyboard ready", 5, start)
        vm.run_program("hello", status=17)
        print(controller, "external hub, child hotplug, FAT and root port reuse: OK")
    except Exception:
        print(vm.serial()[-2600:])
        raise
    finally:
        vm.stop()
        vm.cleanup()


def hotplug(iso, controller, disk):
    vm = Ciel(iso, mem=8, verbose=False)
    try:
        vm.start(extra=["-device", controller + ",id=host", "-boot", "d",
                        "-drive", f"file={disk},format=raw,if=none,id=flash"])
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("text console ready", 15)
        vm.cmd("device_add", driver="usb-storage", bus="host.0", port="1", drive="flash", id="stick")
        assert vm.wait_for_serial("[media] Mount usb0 read-only?", 6)
        vm.key("esc")
        assert vm.wait_for_serial("Left unmounted", 3)
        start_manager(vm, "diskman media ro")
        vm.cmd("device_del", id="stick")
        assert vm.wait_for_serial("storage device removed", 4)
        time.sleep(.5)
        vm.cmd("human-monitor-command", **{"command-line": f"drive_add 0 if=none,id=again,file={disk},format=raw"})
        vm.cmd("device_add", driver="usb-storage", bus="host.0", port="1", drive="again", id="stick2")
        assert vm.wait_for_serial("[media] usb0: Mounted read-only", 6)
        assert "disk-16-payload" in vm.run_program("cat", args="/volumes/VOL16/VALUE.TXT")
        start = start_manager(vm, "diskman rw usb0")
        assert vm.wait_for_serial("Done: usb0", 5, start)
        vm.start_jobs("cp /volumes/VOL16/VALUE.TXT /volumes/VOL16/COPY.TXT", "ring 3 exit status 0")
        start = start_manager(vm, "diskman unmount usb0")
        assert vm.wait_for_serial("Done: usb0", 5, start)
        vm.line("shutdown")
        assert vm.proc.wait(timeout=15) == 0
    except Exception:
        print(vm.serial()[-1850:])
        raise
    finally:
        vm.stop()
        vm.cleanup()
    assert subprocess.check_output(["mtype", "-i", disk, "::COPY.TXT"]) == b"disk-16-payload\n"
    subprocess.run(["fsck.fat", "-n", disk], check=True)
    print(controller, "hotplug, decline, reconnect, read-only mount and write: OK")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        image = fat_image(Path(tmp), 16)
        for model in sys.argv[2:] or ["piix3-usb-uhci", "pci-ohci", "usb-ehci", "qemu-xhci"]:
            check(sys.argv[1], model, image)
            hid(sys.argv[1], model)
            if model in ("piix3-usb-uhci", "pci-ohci"):
                hub(sys.argv[1], model, image)
            work = Path(tmp) / model
            work.mkdir()
            hotplug(sys.argv[1], model, fat_image(work, 16))
