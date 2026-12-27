"""Optional QMP benchmark: first complete frame, selection latency and live RAM.

Run with a matching ISO/ELF pair. Wall time includes QEMU display polling;
compare repeated runs on the same host, not against a fixed pass threshold.
"""
import argparse
import re
import statistics
import subprocess
import time
import zlib
from pathlib import Path

from PIL import Image

from qemu_test import Ciel


APPS = {"Task Manager": ["ctrl", "shift", "esc"], "Settings": ["meta_l", "i"],
        "File Explorer": ["meta_l", "e"], "Terminal": ["meta_l", "t"],
        "Calculator": ["ret"], "Music Player": ["ret"]}


def drag(vm, symbols, repeats):
    address = re.search(r"^(\w+) B frame_stats$", symbols, re.M)[1]

    def stats():
        raw = vm.cmd("human-monitor-command", **{"command-line": f"xp /14wx 0x{address}"})
        return [int(word, 16) for word in re.findall(r"0x[0-9a-fA-F]+", raw)]

    def move(x, y):
        vm.cmd("input-send-event", events=[
            {"type": "rel", "data": {"axis": axis, "value": value}}
            for axis, value in (("x", x), ("y", y))])

    def button(down):
        vm.cmd("input-send-event", events=[
            {"type": "btn", "data": {"button": "left", "down": down}}])
        time.sleep(.15)

    vm.key("ctrl", "shift", "esc")
    assert vm.wait_for_serial("'Task Manager'")
    time.sleep(2.3)
    # Grab the centered title and move in a loop while the app keeps sampling.
    for _ in range(5):
        move(-100, -100)
        time.sleep(.04)
    for _ in range(4):
        move(90, 0)
        time.sleep(.04)
    move(0, 105 if vm.mem == 8 else 28)
    time.sleep(.15)
    button(True)
    for _ in range(repeats):
        before = stats()
        start = time.monotonic()
        for i in range(160):
            move(5 if (i + 10) % 40 < 20 else -5, 2 if i % 40 < 20 else -2)
            time.sleep(max(0, start + (i + 1) / 80 - time.monotonic()))
        after = stats()
        delta = [(a - b) % 2**32 for a, b in zip(after, before)]
        seconds = time.monotonic() - start
        n = delta[0]
        assert n and delta[5] > 1000000, delta
        print(f"{n/seconds:.1f} fps, compose {delta[3]/n:.1f} ms, present {delta[4]/n:.1f} ms, "
              f"{delta[5]//n} pixels/frame, slow {delta[2]}/{n}, full {delta[1]}, "
              f"merged {delta[11]}, WC {after[13]}")
    button(False)


def measure(vm, kernel, repeats, app, dragging):
    symbols = subprocess.check_output(["nm", "-an", kernel], text=True)
    counters = dict(re.findall(r"^(\w+) b (used_frames|stat_used)$", symbols, re.M))

    def memory():
        result = {}
        for address, name in counters.items():
            value = vm.cmd("human-monitor-command", **{"command-line": f"xp /1wx 0x{address}"})
            result[name] = int(value.split()[-1], 16)
        return result["used_frames"] * 4, result["stat_used"] / 1024

    def sample(keys, region):
        path = Path(vm.tmp) / "frame.ppm"

        def capture():
            vm.cmd("screendump", filename=str(path))
            with Image.open(path) as image:
                return zlib.crc32(image.crop(region).tobytes())

        before = capture()
        frames = []
        start = time.monotonic()
        vm.cmd("send-key", keys=[{"type": "qcode", "data": key} for key in keys],
               **{"hold-time": 12})
        while time.monotonic() - start < 0.85:
            frames.append((capture(), (time.monotonic() - start) * 1000))
            time.sleep(.005)
        assert before != frames[-1][0], "no visible state change"
        return next(ms for crc, ms in frames if crc == frames[-1][0])

    vm.start()
    vm.select_boot_mode("vbe800")
    assert vm.wait_for_serial("[mem ] desktop:"), vm.serial()
    time.sleep(1)
    if dragging:
        return drag(vm, symbols, repeats)
    for title, keys in APPS.items():
        if app and title != app:
            continue
        opened, selection = [], []
        for i in range(repeats):
            base, heap = memory()
            if title in ("Calculator", "Music Player"):
                vm.key("meta_l", "r")
                time.sleep(.45)
                vm.type(title)
                time.sleep(.3)
            pos = len(vm.serial())
            # Exclude overlays and the animated playback position.
            bottom = 375 if title == "Music Player" else 480
            opened.append(sample(keys, (40, 44, 510, bottom)))
            log = vm.serial()[pos:]
            assert re.search(rf"opened window \d+ '{re.escape(title)}'", log), log
            if title == "Music Player":
                assert "opened stereo PCM" in log, log
            used, allocated = memory()
            if title == "Settings":
                selection.append(sample(["right"], (54, 70, 395, 265)))
            closing = len(vm.serial())
            vm.key("alt", "f4")
            assert vm.wait_for_serial("closed window", 3, closing), vm.serial()[pos:]
            time.sleep(.4)
            if not i:
                print(f"{title}: physical +{used-base} KiB, heap +{allocated-heap:.1f} KiB, "
                      f"physical after close {memory()[0]-base:+} KiB")
        print(f"  open median {statistics.median(opened):.0f} ms", [round(x) for x in opened])
        if selection:
            print(f"  select median {statistics.median(selection):.0f} ms", [round(x) for x in selection])


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--iso", type=Path, default=Path("build/ciel.iso"))
    parser.add_argument("--mem", type=int, default=8)
    parser.add_argument("--repeats", type=int, default=3)
    parser.add_argument("--drag", action="store_true")
    parser.add_argument("--app", choices=APPS, help="measure one application after fresh boot")
    args = parser.parse_args()
    machine = Ciel(str(args.iso), mem=args.mem, verbose=False)
    try:
        measure(machine, args.iso.with_suffix(".elf"), args.repeats, args.app, args.drag)
    finally:
        machine.stop()
        machine.cleanup()
