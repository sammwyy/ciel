"""Exercise firmware-mode blits, overlapping moves and CPU repaint at 8 MiB."""
from pathlib import Path
import subprocess
import sys
import time

from PIL import Image

from qemu_test import Ciel
from ui_bench import counters_at, drag


def check(iso, symbols, model, driver):
    vm = Ciel(iso, mem=8, vga="none", verbose=False)
    try:
        vm.start(extra=["-nic", "none", "-device", "ati-vga,model=" + model])
        vm.select_boot_mode("vbe800")
        assert vm.wait_for_serial("[mem ] desktop:")
        assert f"[mod ] loaded video/{driver}.ko" in vm.serial()
        assert "verified VBE fill and copy" in vm.serial()
        drag(vm, symbols, 0, False)
        vm.key("ctrl", "alt", "t")
        assert vm.wait_for_serial("[page] shell.elf")
        vm.line("edit")
        assert vm.wait_for_serial("'Text Editor'")
        time.sleep(1)
        _, _, _, copies, fills, failures = counters_at(vm, symbols, "scanout_stats", 6)
        assert copies and fills and not failures, (copies, fills, failures)
        # Sample a static area away from the clock, cursor and caret.
        _, back = counters_at(vm, symbols, "fb", 2)
        dump = Path(vm.tmp) / "frame.raw"
        vm.cmd("pmemsave", val=back, size=800 * 600 * 4, filename=str(dump))
        expected = Image.frombytes("RGB", (800, 600), dump.read_bytes(), "raw", "BGRX")
        picture = Path(vm.tmp) / "frame.ppm"
        vm.cmd("screendump", filename=str(picture))
        region = (260, 350, 540, 410)
        with Image.open(picture) as image:
            assert image.crop(region).tobytes() == expected.crop(region).tobytes()
        print(f"8 MiB {model}: {copies} moves, {fills} fills, visible editor matches RAM: OK")
    except Exception:
        print(vm.serial()[-4000:])
        raise
    finally:
        vm.stop()
        vm.cleanup()


if __name__ == "__main__":
    devices = subprocess.check_output(["qemu-system-i386", "-device", "help"], text=True)
    if '"ati-vga"' not in devices:
        print("Skipping ATI: QEMU has no ati-vga")
    else:
        symbols = subprocess.check_output(["nm", "-an", sys.argv[2]], text=True)
        for model, driver in [("rage128p", "rage128"), ("rv100", "radeon")]:
            check(sys.argv[1], symbols, model, driver)
