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


def counters_at(vm, symbols, name, count):
    address = re.search(rf"^(\w+) [Bb] {name}$", symbols, re.M)[1]
    raw = vm.cmd("human-monitor-command", **{"command-line": f"xp /{count}wx 0x{address}"})
    return [int(word, 16) for word in re.findall(r"0x[0-9a-fA-F]+", raw)]


def frame_stats(vm, symbols):
    return counters_at(vm, symbols, "frame_stats", 14)


def load_stats(vm, symbols):
    return (counters_at(vm, symbols, "load_stats", 4) +
            counters_at(vm, symbols, "optical_stats", 3))


def changes(after, before):
    return [(a - b) % 2**32 for a, b in zip(after, before)]


def drag(vm, symbols, repeats, full_hd):
    width, height = (1920, 1080) if full_hd else (800, 600)
    assert f"[gfx ] {width}x{height}x32 back buffer" in vm.serial(), vm.serial()
    mx, my = width // 2, height // 2

    def move(x, y):
        nonlocal mx, my
        if vm.vga == "virtio":
            mx = max(0, min(width - 1, mx + x))
            my = max(0, min(height - 1, my + y))
            x, y = round(mx * 32767 / (width - 1)), round(my * 32767 / (height - 1))
        vm.cmd("input-send-event", events=[
            {"type": "abs" if vm.vga == "virtio" else "rel", "data": {"axis": axis, "value": value}}
            for axis, value in (("x", x), ("y", y))])

    def button(down):
        vm.cmd("input-send-event", events=[
            {"type": "btn", "data": {"button": "left", "down": down}}])
        time.sleep(.15)

    def travel(dx, dy):
        while dx or dy:
            x, y = (max(-100, min(100, d)) for d in (dx, dy))
            move(x, y)
            dx -= x
            dy -= y
            time.sleep(.04)

    def desktop():
        # Compare the whole workspace, not a particular theme or icon.
        # Park the cursor in the same place and exclude the live clock.
        travel(-width, -height)
        time.sleep(.25)
        path = Path(vm.tmp) / "desktop.ppm"
        vm.cmd("screendump", filename=str(path))
        with Image.open(path) as image:
            return image.crop((0, 0, image.width, image.height - 30)).tobytes()

    original = desktop()
    if vm.vga == "virtio":
        assert "hardware cursor enabled" in vm.serial(), vm.serial()
        before = counters_at(vm, symbols, "gpu_cursor_moves", 1)
        travel(12, 12)
        time.sleep(.08)
        assert changes(counters_at(vm, symbols, "gpu_cursor_moves", 1), before)[0]
        travel(-12, -12)
    vm.key("ctrl", "shift", "esc")
    assert vm.wait_for_serial("opened window 1 'Task Manager'")
    match = re.search(r"opened window 1 'Task Manager' \((\d+)x(\d+)\)", vm.serial())
    w, h = map(int, match.groups())
    left, top = (width - w) // 2, (height - 30 - h) // 2
    time.sleep(2.3)
    if full_hd:
        # Move the centered window first so the workspace won't clip the resize.
        travel(left + 100, top + 11)
        button(True)
        travel(100 - left, 60 - top)
        button(False)
        left, top = 100, 60
        travel(w - 106, h - 17)
        button(True)
        travel(1604 - w, 924 - h)
        button(False)
        time.sleep(.6)
        travel(-width, -height)
    travel(width // 2, top + 11)
    time.sleep(.15)
    button(True)
    # Verify actual motion independently of how many pixels get uploaded.
    def caption(offset):
        path = Path(vm.tmp) / "caption.ppm"
        vm.cmd("screendump", filename=str(path))
        with Image.open(path) as image:
            x = left + offset
            # Rounded corners expose different wallpaper after the move.
            return image.crop((x, top + 2, x + 48, top + 22)).tobytes()

    title = caption(0)
    travel(32, 0)
    time.sleep(.15)
    assert caption(32) == title and caption(0) != title, "window did not follow the pointer"
    travel(-32, 0)
    time.sleep(.15)
    for _ in range(repeats):
        before = frame_stats(vm, symbols)
        if vm.vga == "virtio":
            dma = counters_at(vm, symbols, "scanout_stats", 3)
        start = time.monotonic()
        for i in range(160):
            move(5 if (i + 10) % 40 < 20 else -5, 2 if i % 40 < 20 else -2)
            time.sleep(max(0, start + (i + 1) / 80 - time.monotonic()))
        after = frame_stats(vm, symbols)
        delta = changes(after, before)
        seconds = time.monotonic() - start
        n = delta[0]
        if vm.vga == "virtio":
            cmds, kicks, uploaded = changes(counters_at(vm, symbols, "scanout_stats", 3), dma)
            assert n and uploaded and not delta[5], delta
            print(f"VirtIO: {uploaded//n} DMA pixels/frame, {cmds} commands, {kicks} kicks")
        else:
            assert n and delta[5], delta
        print(f"{n/seconds:.1f} fps, compose {delta[3]/n:.1f} ms, present {delta[4]/n:.1f} ms, "
              f"{delta[5]//n} CPU pixels/frame, slow {delta[2]}/{n}, full {delta[1]}, "
              f"merged {delta[11]}, WC {after[13]}")
    button(False)
    vm.key("alt", "f4")
    assert vm.wait_for_serial("closed window"), vm.serial()
    assert desktop() == original, "drag or close left stale pixels in the workspace"
    print("Workspace restored after drag and close: OK")
    if vm.vga == "vmware":
        for name in ("svga_copies", "svga_fills"):
            count, = counters_at(vm, symbols, name, 1)
            assert count and "blit timeout" not in vm.serial(), vm.serial()
            print(f"{name}: {count}")


def measure(vm, kernel, repeats, app, dragging, full_hd, playback, profile):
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

    if full_hd:
        vm.start(extra=("-device", "VGA,xres=1920,yres=1080,vgamem_mb=16"))
    else:
        tablet = ("-device", "piix3-usb-uhci,id=host", "-device", "usb-tablet,bus=host.0")
        vm.start(extra=tablet if vm.vga == "virtio" else ())
        vm.select_boot_mode("vbe800")
    assert vm.wait_for_serial("[mem ] desktop:"), vm.serial()
    time.sleep(1)
    if dragging:
        return drag(vm, symbols, repeats, full_hd)
    for title, keys in APPS.items():
        if app and title != app:
            continue
        opened, selection = [], []
        for i in range(repeats):
            base, heap = memory()
            if title in ("Calculator", "Music Player"):
                vm.key("meta_l", "r")
                time.sleep(.45)
                vm.type("play /apps/media_player.app/assets" if playback else title)
                time.sleep(.3)
            pos = len(vm.serial())
            if profile:
                initial = load_stats(vm, symbols)
            if playback:
                vm.key("ret")
                assert vm.wait_for_serial("opened stereo PCM", start=pos), vm.serial()[pos:]
                # Exclude the initial library layout; include the final stop indicator.
                time.sleep(.65)
                before = frame_stats(vm, symbols)
                time.sleep(2.05)
                delta = changes(frame_stats(vm, symbols), before)
                assert delta[6] and delta[9], delta
                print(f"Playback: {delta[6]} commits, {delta[7]} ms paint, "
                      f"{delta[8]} tiles sent, {delta[9]} changed, {delta[12]} bytes")
            else:
                opened.append(sample(keys, (40, 44, 510, 480)))
            if profile:
                elf, link, fault, pages, io, commands, sectors = changes(load_stats(vm, symbols), initial)
                print(f"  {title} (M TSC ticks): ELF {elf/1e6:.2f}, link {link/1e6:.2f}, "
                      f"page-in {fault/1e6:.2f} ({pages} pages); "
                      f"ATAPI {io/1e6:.2f} ({commands} commands, {sectors} sectors)")
            log = vm.serial()[pos:]
            assert re.search(rf"opened window \d+ '{re.escape(title)}'", log), log
            if title == "Music Player":
                assert ("opened stereo PCM" in log) == playback, log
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
        if opened:
            print(f"  open median {statistics.median(opened):.0f} ms", [round(x) for x in opened])
        if selection:
            print(f"  select median {statistics.median(selection):.0f} ms", [round(x) for x in selection])


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--iso", type=Path)
    parser.add_argument("--mem", type=int, default=8)
    parser.add_argument("--repeats", type=int, default=3)
    parser.add_argument("--profile", action="store_true", help="report loader and optical counters")
    scenario = parser.add_mutually_exclusive_group()
    scenario.add_argument("--drag", action="store_true")
    scenario.add_argument("--playback", action="store_true", help="sample track redraws on the test ISO")
    scenario.add_argument("--app", choices=APPS, help="measure one application after fresh boot")
    parser.add_argument("--full-hd", action="store_true", help="drag a 1600x900 client at 1920x1080")
    adapter = parser.add_mutually_exclusive_group()
    adapter.add_argument("--svga", action="store_true", help="exercise QEMU's VMware SVGA II FIFO")
    adapter.add_argument("--virtio", action="store_true", help="exercise VirtIO GPU scanout")
    args = parser.parse_args()
    if not args.iso:
        args.iso = Path("build/ciel-test.iso" if args.playback else "build/ciel.iso")
    if args.full_hd and (not args.drag or args.mem < 64):
        parser.error("--full-hd requires --drag and --mem 64 or more")
    if (args.svga or args.virtio) and args.full_hd:
        parser.error("--full-hd uses a standard VGA monitor profile")
    machine = Ciel(str(args.iso), mem=args.mem, verbose=False,
                   vga="none" if args.full_hd else "vmware" if args.svga else
                       "virtio" if args.virtio else "std")
    try:
        measure(machine, args.iso.with_suffix(".elf"), args.repeats,
                "Music Player" if args.playback else args.app, args.drag, args.full_hd,
                args.playback, args.profile)
    finally:
        machine.stop()
        machine.cleanup()
