"""Optional Linux benchmark of *visible* GTK titlebar motion, not guest FPS.

Run from the repository root with a matching production ISO and ELF.
Uses its own Xvfb display and disposable USB disk; no real desktop capture.
"""
import os
import re
import statistics
import subprocess
import time

from Xlib import X, display

from qemu_test import Ciel
from ui_bench import changes, counters_at, frame_stats


def measure(vm, screen):
    assert vm.wait_for_serial("[mem ] desktop:"), vm.serial()
    print("Accelerator:", "KVM" if vm.cmd("query-kvm")["enabled"] else "TCG")
    width, height = map(int, re.search(r"desktop starting \((\d+)x(\d+)", vm.serial()).groups())
    absolute = "absolute tablet ready" in vm.serial()
    if os.getenv("VGA") in ("virtio", "virgl", "vmware"):
        assert absolute, vm.serial()
    mx, my = width // 2, height // 2

    def move(dx, dy):
        nonlocal mx, my
        if absolute:
            mx = max(0, min(width - 1, mx + dx))
            my = max(0, min(height - 1, my + dy))
            dx, dy = round(mx * 32767 / (width - 1)), round(my * 32767 / (height - 1))
        vm.cmd("input-send-event", events=[
            {"type": "abs" if absolute else "rel", "data": {"axis": axis, "value": value}}
            for axis, value in (("x", dx), ("y", dy))])

    def travel(dx, dy):
        while dx or dy:
            x, y = (max(-90, min(90, d)) for d in (dx, dy))
            move(x, y)
            dx -= x
            dy -= y
            time.sleep(.025)

    def button(down):
        vm.cmd("input-send-event", events=[
            {"type": "btn", "data": {"button": "left", "down": down}}])
        time.sleep(.15)

    root = screen.screen().root

    def grab(x, y, w, h):
        return root.get_image(x, y, w, h, X.ZPixmap, 0xffffffff).data

    vm.key("ctrl", "shift", "esc")
    assert vm.wait_for_serial("opened window 1 'Task Manager'"), vm.serial()
    w, h = map(int, re.search(r"'Task Manager' \((\d+)x(\d+)", vm.serial()).groups())
    left, top = (width - w) // 2, (height - 30 - h) // 2
    travel(-width, -height)
    travel(width // 2, top + 11)
    time.sleep(1.6)

    # Find the focused title border below the variable-height GTK menu.
    border = b"\x82\x4b\x2f"
    column = grab(left + 100, top, 1, 100)
    offset = column.find(border)
    assert offset >= 0, "expected an unscaled GTK window and default theme"
    y = top + offset // 4
    if absolute:
        assert "hardware cursor enabled" in vm.serial(), vm.serial()
        screen.xfixes_query_version()
        sprite = screen.xfixes_get_cursor_image(root)
        assert sprite.width in (32, 64) and any(sprite.cursor_image), "missing guest cursor"

    button(True)
    # Include the top client rows: a flipped texture copy can leave just
    # this strip behind even when the titlebar moves correctly.
    client = grab(left + 6, y + 23, w - 14, 64)
    move(55, 27)
    time.sleep(.2)
    assert grab(left + 61, y + 50, w - 14, 64) == client, "stale client after diagonal move"
    move(-55, -27)
    time.sleep(.2)

    symbols = subprocess.check_output(["nm", "-an", "build/ciel.elf"], text=True)
    before = frame_stats(vm, symbols)
    stamps = []
    previous = None
    start = time.monotonic()
    i = 0
    while (elapsed := time.monotonic() - start) < 4:
        if elapsed >= i / 125:
            move(3 if (i + 25) % 100 < 50 else -3, 0)
            i += 1
        pos = grab(left - 100, y, 220, 1).find(border)
        if pos >= 0 and pos != previous:
            stamps.append(elapsed)
            previous = pos
        time.sleep(.002)
    frames = changes(frame_stats(vm, symbols), before)[0]
    button(False)
    assert len(stamps) > 2, "no visible drag"
    intervals = sorted(1000 * (b - a) for a, b in zip(stamps, stamps[1:]))
    print(f"{width}x{height}: guest {frames/elapsed:.1f} fps, visible {len(stamps)/elapsed:.1f}/s, "
          f"intervals median {statistics.median(intervals):.1f} ms, "
          f"p95 {intervals[int(.95 * len(intervals))]:.1f} ms, max {max(intervals):.1f} ms")
    if os.getenv("VGA") == "virgl":
        copies, = counters_at(vm, symbols, "virgl_copies", 1)
        assert copies and "scanout failed" not in vm.serial(), vm.serial()
        print(f"VirGL texture moves: {copies}")


if __name__ == "__main__":
    vm = Ciel("build/ciel.iso", verbose=False)
    xvfb = subprocess.Popen(["Xvfb", "-displayfd", "1", "-screen", "0", "1920x1200x24",
                             "-nolisten", "tcp", "-noreset"], stdout=subprocess.PIPE,
                            stderr=subprocess.DEVNULL, text=True)
    try:
        number = xvfb.stdout.readline().strip()
        assert number.isdigit(), "Xvfb failed"
        env = dict(os.environ, DISPLAY=f":{number}", GDK_BACKEND="x11", ISO=vm.iso,
                   USB_IMAGE=vm.tmp + "/usb.img", USB_SOURCE=vm.tmp + "/empty",
                   USB_SIZE="64M", AUDIODEV="driver=none,id=ciel-audio")
        with open(vm.serial_path, "w") as log:
            vm.launch(["tools/run.sh", "--serial-stdio", "-qmp", "tcp:127.0.0.1:4455,server,nowait",
                       "-no-reboot"], env=env, stdout=log)
            measure(vm, display.Display(env["DISPLAY"]))
    finally:
        vm.stop()
        vm.cleanup()
        xvfb.terminate()
        xvfb.wait()
