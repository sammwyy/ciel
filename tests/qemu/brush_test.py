"""Edit and publish images in the 8 MiB desktop; inspect them from a second process."""
import sys
import time

from qemu_test import Ciel, finish_portal, portal
from tray_test import TABLET, click


def exercise(vm):
    assert vm.wait_for_serial("desktop starting (800x600"), vm.serial()
    time.sleep(.4)
    vm.key("meta_l", "r")
    assert vm.wait_for_serial("'Run'", 5)
    vm.line("brush")
    assert vm.wait_for_serial("'Brush'", 5), vm.serial()[-600:]
    time.sleep(.4)
    vm.key("t")
    vm.key("f")
    click(vm, 421, 300)
    vm.key("ctrl", "z")
    vm.key("ctrl", "y")
    vm.key("c")
    time.sleep(.3)
    vm.type("#3979cc80")
    click(vm, 521, 375)
    vm.key("ret")
    vm.key("t")
    click(vm, 541, 496)  # Recall the custom swatch, including exact alpha.
    vm.key("b")
    click(vm, 422, 301)
    portal(vm, "Save as")
    finish_portal(vm, "original.png")
    time.sleep(.35)
    portal(vm, "Save as")
    finish_portal(vm, "copy.webp")
    time.sleep(.35)
    # Reopen the WebP and add a second dot with a straight-alpha PNG paste.
    portal(vm, "Open file")
    finish_portal(vm)
    assert vm.wait_for_serial("cached libwebp.so.1", 5), vm.serial()[-700:]
    time.sleep(.3)
    vm.key("ctrl", "a")
    vm.key("ctrl", "c")
    time.sleep(.4)
    vm.key("ctrl", "v")
    time.sleep(.4)
    for x, down in ((400, True), (460, False)):
        vm.cmd("input-send-event", events=[
            {"type": "abs", "data": {"axis": "x", "value": round(x * 32767 / 799)}},
            {"type": "abs", "data": {"axis": "y", "value": round(310 * 32767 / 599)}}])
        time.sleep(.2)
        vm.cmd("input-send-event", events=[
            {"type": "btn", "data": {"button": "left", "down": down}}])
        time.sleep(.2)
    vm.key("ret")
    time.sleep(.3)
    vm.key("ctrl", "s")
    time.sleep(.4)
    # An impossible allocation must leave the previous picture usable.
    vm.key("ctrl", "n")
    time.sleep(.2)
    vm.line("4096\t4096")
    vm.key("ctrl", "s")
    time.sleep(.4)
    start = len(vm.serial())
    vm.key("alt", "f4")
    assert vm.wait_for_serial("exit main.elf:", 5, start), vm.serial()[start:]
    vm.key("ctrl", "alt", "t")
    assert vm.wait_for_serial("[page] shell.elf", 5, start)
    vm.run_program("mediaprobe", args="brush")
    print("Brush: RGBA, undo/redo, Save As, WebP reopen, clipboard, Save and low memory (8 MiB): OK")


if __name__ == "__main__":
    vm = Ciel(sys.argv[1], mem=8, verbose=False)
    try:
        vm.start(extra=TABLET)
        exercise(vm)
    finally:
        vm.stop()
        vm.cleanup()
