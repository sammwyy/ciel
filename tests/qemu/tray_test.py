"""Drive the real shell with a USB tablet and verify settings from ring 3."""
from pathlib import Path
import re
import sys
import tempfile
import time

from qemu_test import Ciel
from storage_test import fat_image


TABLET = ["-device", "piix3-usb-uhci,id=host", "-device", "usb-tablet,bus=host.0,port=1"]


def click(vm, x, y, button="left"):
    vm.cmd("input-send-event", events=[
        {"type": "abs", "data": {"axis": axis, "value": round(pos * 32767 / limit)}}
        for axis, pos, limit in (("x", x, 799), ("y", y, 599))])
    time.sleep(.12)
    for down in (True, False):
        vm.cmd("input-send-event", events=[
            {"type": "btn", "data": {"button": button, "down": down}}])
        time.sleep(.15)


def desktop_actions(vm):
    def choose(x, y, option, marker):
        start = len(vm.serial())
        click(vm, x, y, "right")
        for _ in range(option):
            vm.key("down")
        vm.key("ret")
        assert vm.wait_for_serial(marker, 5, start), vm.serial()[start:]
        time.sleep(.23)

    def finish(name=None):
        start = len(vm.serial())
        if name is not None:
            vm.line(name)
        else:
            vm.key("esc")
        assert vm.wait_for_serial("exit main.elf", 5, start), vm.serial()[start:]
        time.sleep(.25)

    first = int(re.search(r"(\d+) icons\)", vm.serial())[1])
    x, y = 48 + 92*(first//6), 42 + 84*(first%6)
    choose(320, 210, 1, "'New file'")
    finish("sample.txt")
    choose(x, y, 8, "'Properties'")
    finish()
    choose(x, y, 6, "'Rename'")
    finish("test name")  # Keep the selected file's extension.
    choose(x, y, 4, "exit main.elf")  # Copy
    choose(x, y, 5, "exit main.elf")  # Paste: create a sibling, never overwrite
    choose(x, y, 7, "'Delete item?'")
    finish()  # Cancel the deletion
    choose(320, 210, 2, "'New folder'")
    finish("another folder")


def exercise(vm):
    assert vm.wait_for_serial("desktop starting (800x600"), vm.serial()
    desktop_actions(vm)
    vm.key("ctrl", "alt", "t")
    assert vm.wait_for_serial("[page] shell.elf", 5)
    vm.run_program("desktoplinks", args="menus")
    for _ in range(2):
        start = len(vm.serial())
        vm.start_jobs("run /tests/trayprobe.elf", "'Tray probe'")
        vm.key("meta_l", "down")
        click(vm, 577, 585)
        assert vm.wait_for_serial("ring 3 exit status 0\n", 5, start), vm.serial()[start:]
    click(vm, 677, 585)
    click(vm, 676, 505)  # Half volume
    click(vm, 602, 545)  # Mute
    click(vm, 627, 585)
    click(vm, 599, 515)  # ES
    vm.start_jobs("run &tests&trayprobe.elf spanish", "ring 3 exit status 0")  # ES: Shift+7 = /
    click(vm, 627, 585)
    click(vm, 599, 485)  # EN
    def move_icon(x, y):
        click(vm, x, y, "right")
        vm.key("down")
        vm.key("ret")
        time.sleep(.2)

    move_icon(710, 585)  # Move memory into overflow
    click(vm, 618, 585)
    move_icon(532, 489)  # Show on taskbar again
    move_icon(710, 585)
    start = len(vm.serial())
    vm.start_jobs("settings taskbar", "'Taskbar'")
    vm.key("8")  # Hide clock, keeping the context menu change
    vm.key("ret")
    assert vm.wait_for_serial("ring 3 exit status 0\n", 5, start), vm.serial()[start:]
    vm.run_program("trayprobe", args="check")
    click(vm, 680, 585)
    start = len(vm.serial())
    vm.key("down")
    vm.key("ret")  # Hidden memory gauge
    time.sleep(.2)
    vm.key("down")
    vm.key("ret")
    assert vm.wait_for_serial("'Task Manager'", 5, start), vm.serial()[start:]
    vm.key("alt", "f4")
    time.sleep(.5)
    vm.run_program("cat", args="/volumes/VOL16/VALUE.TXT")
    click(vm, 706, 585)  # USB after hiding memory and clock
    click(vm, 762, 462)
    vm.run_program("cat", status=1, args="/volumes/VOL16/VALUE.TXT")
    print("8 MiB: desktop file actions, app tray events, audio, layout, hidden icons and USB unmount: OK")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        disk = fat_image(Path(tmp), 16)
        vm = Ciel(sys.argv[1], mem=8, verbose=False)
        try:
            vm.start(extra=TABLET + ["-boot", "d", "-drive", f"file={disk},format=raw,if=none,id=d,readonly=on",
                                     "-device", "usb-storage,bus=host.0,drive=d,port=2"])
            exercise(vm)
        finally:
            vm.stop()
            vm.cleanup()
