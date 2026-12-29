"""Check bounded idle, timer selection and wakeup on a quiet desktop."""
import argparse
from pathlib import Path
import subprocess
import time

from qemu_test import Ciel
from ui_bench import counters_at


def measure(iso, accel, tablet, mem=8):
    symbols = subprocess.check_output(["nm", "-an", Path(iso).with_suffix(".elf")], text=True)
    vm = Ciel(iso, mem=mem, vga="virtio", verbose=False)
    args = ["-accel", accel, "-nic", "none"]
    if accel == "kvm":
        args += ["-cpu", "host"]
    if tablet:
        args += ["-device", "piix3-usb-uhci,id=host", "-device", "usb-tablet,bus=host.0"]
    try:
        vm.start(extra=args)
        assert vm.wait_for_serial("[mem ] desktop:"), vm.serial()
        assert vm.cmd("query-kvm")["enabled"] == (accel == "kvm")
        assert ("absolute tablet ready" in vm.serial()) == tablet, vm.serial()
        time.sleep(.5)

        if mem == 16:
            assert "fenced 2D staging enabled" in vm.serial(), vm.serial()
            gpu_before, = counters_at(vm, symbols, "gpu_irqs", 1)
        else:
            assert "staging enabled" not in vm.serial()

        def sample():
            return [counters_at(vm, symbols, name, 1)[0]
                    for name in ("ticks", "timer_irqs", "idle_ticks")]

        start = sample()
        time.sleep(2)
        elapsed, irqs, halted = [(b - a) & 0xffffffff for a, b in zip(start, sample())]
        timer = "LAPIC" if "LAPIC timer:" in vm.serial() else "PIT"
        print(f"{accel}, {timer}, {mem} MiB, {'tablet' if tablet else 'PS/2'}: {elapsed} guest ms, "
              f"{halted} idle ms, {irqs * 1000 / max(1, elapsed):.1f} timer IRQ/s")
        assert 1500 < elapsed < 2750 and halted > elapsed * .8
        assert 0 < irqs < elapsed * .05
        if tablet:
            assert "HID wakeups on IRQ" in vm.serial(), vm.serial()
            initial, = counters_at(vm, symbols, "uhci_irqs", 1)
            vm.cmd("input-send-event", events=[
                {"type": "abs", "data": {"axis": "x", "value": 2048}}])
            time.sleep(.15)
            assert counters_at(vm, symbols, "uhci_irqs", 1)[0] > initial
        if mem == 16:
            # The taskbar is submitted once per second but only shows minutes.
            assert counters_at(vm, symbols, "gpu_irqs", 1)[0] > gpu_before
            assert "scanout failed" not in vm.serial(), vm.serial()
        vm.key("ctrl", "shift", "esc")
        assert vm.wait_for_serial("opened window 1 'Task Manager'"), vm.serial()
    finally:
        vm.stop()
        vm.cleanup()


def effects(iso):
    symbols = subprocess.check_output(["nm", "-an", Path(iso).with_suffix(".elf")], text=True)
    vm = Ciel(iso, mem=8, vga="virtio", verbose=False)
    try:
        vm.start()
        assert vm.wait_for_serial("desktop starting"), vm.serial()
        vm.key("ctrl", "alt", "t")
        assert vm.wait_for_serial("[page] shell.elf", 5)
        vm.start_jobs("settings power", "'Power'")
        for mode in ("pipes", "Ciel", "display off"):
            start = len(vm.serial())
            if mode == "Ciel":
                vm.key("c")
            vm.key("s" if mode == "display off" else "p")
            assert vm.wait_for_serial("[idle] " + mode, 4, start), vm.serial()
            time.sleep(.2)
            before, = counters_at(vm, symbols, "gpu_frames", 1)
            time.sleep(.5)
            after, = counters_at(vm, symbols, "gpu_frames", 1)
            assert (after == before) == (mode == "display off"), (mode, before, after)
            vm.key("esc")
            assert vm.wait_for_serial("[idle] awake", 4, start), vm.serial()
            assert "closed window" not in vm.serial()[start:]
        vm.key("esc")
        assert vm.wait_for_serial("exit main.elf", 5), vm.serial()
        assert "scanout failed" not in vm.serial()
        print("Saver animation, suspended scanout and wake input: OK")
    finally:
        vm.stop()
        vm.cleanup()


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--iso", default="build/ciel.iso")
    parser.add_argument("--accel", choices=["tcg", "kvm"], default="tcg")
    options = parser.parse_args()
    for usb in (False, True):
        measure(options.iso, options.accel, usb)
    measure(options.iso, options.accel, False, 16)
    effects(options.iso)
