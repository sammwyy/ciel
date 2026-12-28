"""Cross-window file drops in a disposable 8 MiB Live desktop."""
import re
import sys
import time

from qemu_test import Ciel


def exercise(vm):
    def move(x, y):
        vm.cmd("input-send-event", events=[
            {"type": "abs", "data": {"axis": a, "value": round(p * 32767 / end)}}
            for a, p, end in (("x", x, 799), ("y", y, 599))])
        time.sleep(.12)

    def button(down, name="left"):
        vm.cmd("input-send-event", events=[
            {"type": "btn", "data": {"button": name, "down": down}}])
        time.sleep(.15)

    def drag(origin, target, cancel=False):
        move(*origin)
        button(True)
        move(*target)
        if cancel:
            vm.key("esc")
        button(False)
        time.sleep(.55)

    def key(marker, *keys):
        start = len(vm.serial())
        vm.key(*keys)
        assert vm.wait_for_serial(marker, 6, start), vm.serial()[start:]
        time.sleep(.25)

    assert vm.wait_for_serial("desktop starting (800x600"), vm.serial()
    first = int(re.search(r"(\d+) icons\)", vm.serial())[1])
    key("[page] shell.elf", "ctrl", "alt", "t")
    vm.start_jobs("archiver /tests/lib/pack.zip", "'Archiver'")
    # The compact desktop cascades windows by 26 px. Right-clicking the
    # second item must select it, not the initially highlighted folder.
    move(174, 169)
    button(True, "right")
    button(False, "right")
    vm.key("down")
    key("'Select folder'", "ret")
    key("exit file_dialog.elf", "esc")
    drag((174, 146), (745, 493), cancel=True)
    drag((174, 169), (745, 493))  # Archive file -> desktop
    key("'File Explorer'", "meta_l", "e")
    vm.key("ctrl", "l")
    vm.line("/users/sammy/documents")
    drag((330, 102), (530, 172))  # Leave both clients exposed.
    desktop_file = (48 + 92 * (first // 6), 42 + 84 * (first % 6))
    drag(desktop_file, (675, 390))  # Desktop -> Explorer
    drag((174, 146), (675, 390))  # Archive folder -> Explorer
    drag((635, 278), (230, 515))  # Explorer folder -> desktop
    move(176, 78)
    button(True)
    button(False)
    vm.key("ctrl", "n")
    drag((635, 278), (168, 224))  # Explorer folder -> Archiver
    drag(desktop_file, (168, 224))  # Desktop -> Archiver
    move(176, 78)
    button(True)
    button(False)
    key("'Save as'", "ctrl", "s")
    key("exit file_dialog.elf", "ret")
    time.sleep(.6)
    drag(desktop_file, (635, 278))  # Target a folder row instead of the current directory.
    for _ in range(2):
        key("exit main.elf", "alt", "f4")
    vm.run_program("archives", args="drop")
    print("8 MiB: desktop, Explorer and Archiver file/folder drops and ZIP content: OK")


if __name__ == "__main__":
    vm = Ciel(sys.argv[1], mem=8, verbose=False)
    try:
        vm.start(extra=["-device", "piix3-usb-uhci,id=host", "-device", "usb-tablet,bus=host.0"])
        exercise(vm)
    finally:
        vm.stop()
        vm.cleanup()
