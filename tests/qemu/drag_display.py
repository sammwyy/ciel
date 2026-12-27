"""Optional Linux benchmark of *visible* GTK titlebar motion, not guest FPS.

Run from the repository root with a matching production ISO and ELF.
Uses its own Xvfb display and disposable USB disk; no real desktop capture.
"""
import os
from pathlib import Path
import re
import statistics
import subprocess
import time

from PIL import Image, ImageChops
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
        vm.key("alt", "f4")
        assert vm.wait_for_serial("closed window 1"), vm.serial()
        vm.key("meta_l", "i")
        assert vm.wait_for_serial("opened window 2 'Settings'"), vm.serial()
        w, h = map(int, re.search(r"'Settings' \((\d+)x(\d+)", vm.serial()).groups())
        time.sleep(3)  # Wait for the launch notification to uncover the workspace.
        workspace = grab(0, offset // 4, width, height)
        rgb = Image.frombytes("RGB", (width, height), workspace, "raw", "BGRX").tobytes()
        top, left = divmod(rgb.index(border[::-1] * (w - 4)) // 3, width)
        left -= 2
        travel(left + w - 6 - mx, top + h - 6 - my)
        time.sleep(.1)

        def content(cw, ch):
            data = grab(left + 2, top + offset // 4 + 22, cw, ch)
            return Image.frombytes("RGB", (cw, ch), data, "raw", "BGRX")

        original = content(w - 4, h - 24)
        button(True)
        before = counters_at(vm, symbols, "scanout_stats", 3)
        for dx, dy in ((-61, -53), (32, 20)):
            move(dx, dy)
            w, h = w + dx, h + dy
            time.sleep(.2)
            actual = content(w - 4, h - 24)
            expected = original.resize(actual.size, Image.Resampling.NEAREST)
            # Ignore the grip strip and nearest-neighbor tie breaking.
            diff = ImageChops.difference(actual, expected).crop((0, 0, w - 4, h - 55))
            errors = sum(diff.convert("L").histogram()[2:])
            assert errors < diff.width * diff.height // 100, (errors, actual.size)
        pixels = changes(counters_at(vm, symbols, "scanout_stats", 3), before)[2]
        assert 0 < pixels < w * h, pixels
        button(False)
        scales, = counters_at(vm, symbols, "virgl_scales", 1)
        assert scales >= 2 and "scanout failed" not in vm.serial(), vm.serial()
        print(f"VirGL resize blits: {scales}, DMA pixels: {pixels}")
        vm.key("alt", "f4")
        assert vm.wait_for_serial("closed window 2"), vm.serial()
        vm.key("ctrl", "alt", "t")
        assert vm.wait_for_serial("[page] shell.elf"), vm.serial()
        before = counters_at(vm, symbols, "scanout_stats", 6)
        vm.line("edit")
        assert vm.wait_for_serial("'Text Editor'"), vm.serial()
        time.sleep(1)
        delta = changes(counters_at(vm, symbols, "scanout_stats", 6), before)
        assert delta[4] and not delta[5], delta
        # Compare the visible editor interior against the canonical guest
        # buffer, not a hard-coded palette or a driver counter alone.
        _, back = counters_at(vm, symbols, "fb", 2)
        dump = Path(vm.tmp) / "frame.raw"
        vm.cmd("pmemsave", val=back, size=width * height * 4, filename=str(dump))
        expected = Image.frombytes("RGB", (width, height), dump.read_bytes(), "raw", "BGRX")
        actual = Image.frombytes("RGB", (width, height), grab(0, offset // 4, width, height),
                                 "raw", "BGRX")
        middle = (width//2 - 140, height//2, width//2 + 140, height//2 + 90)
        assert not ImageChops.difference(actual, expected).crop(middle).getbbox()
        print(f"VirGL solid fills: {delta[4]}, editor pixels match guest RAM")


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
