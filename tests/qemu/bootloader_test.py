#!/usr/bin/env python3
"""Check BIOS self-test and fallback when RAM or graphics are unavailable."""

import argparse
from pathlib import Path
import re
import subprocess

from qemu_test import Ciel


def verify_copy(iso, kernel):
    # SeaBIOS services USB keyboard reports on timer ticks, including
    # during the loader's real-mode copies above the first MiB.
    vm = Ciel(iso, mem=8, verbose=False)
    try:
        vm.start(extra=("-device", "qemu-xhci,id=host", "-device", "usb-kbd,bus=host.0"))
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("text console ready"), vm.serial()
        expected = Path(vm.tmp) / "expected.bin"
        loaded = Path(vm.tmp) / "loaded.bin"
        subprocess.run(["objcopy", "-O", "binary", "-j", ".text", "-j", ".rodata",
                        kernel, expected], check=True)
        vm.cmd("pmemsave", val=0x100000, size=expected.stat().st_size, filename=str(loaded))
        assert loaded.read_bytes() == expected.read_bytes(), "BIOS kernel copy mismatch"
    finally:
        vm.stop()
        vm.cleanup()
    print("SeaBIOS USB keyboard: kernel text and constants match the linked image: OK")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--iso", default="build/ciel.iso")
    parser.add_argument("--test-iso", default="build/ciel-test.iso")
    parser.add_argument("--test-kernel")
    args = parser.parse_args()
    if args.test_kernel:
        verify_copy(args.test_iso, args.test_kernel)

    vm = Ciel(args.test_iso, mem=16, verbose=False, cpus=2)
    try:
        vm.start()
        vm.select_boot_mode("selftest")
        assert vm.wait_for_serial("self-test passed"), vm.serial()
        assert "CPUs online: 2" in vm.serial(), vm.serial()
    finally:
        vm.stop()
        vm.cleanup()

    # Neither CPU implements SSE2. Exercise both context formats twice:
    # the first process leaves the control word and (if present) XMM1 dirty.
    for cpu, mem in (("pentium,-apic", 4), ("pentium3", 8)):
        vm = Ciel(args.test_iso, mem=mem, verbose=False)
        try:
            vm.start(extra=("-cpu", cpu))
            vm.select_boot_mode("text")
            assert vm.wait_for_serial("text console ready"), vm.serial()
            for probe in ("fpu", "fpu", "mathprobe"):
                vm.run_program(probe)
        finally:
            vm.stop()
            vm.cleanup()
    print("Pentium without APIC and Pentium III: x87/SSE isolation and math: OK")

    vm = Ciel(args.test_iso, mem=8, verbose=False, cpus=2)
    try:
        vm.start(extra=("-accel", "tcg", "-cpu", "max"))
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("text console ready"), vm.serial()
        assert "AVX2 (XSAVE)" in vm.serial(), vm.serial()
        for _ in range(2):
            vm.run_program("fpu")
    finally:
        vm.stop()
        vm.cleanup()
    print("AVX2: clean and preserved YMM state across dispatches: OK")

    vm = Ciel(args.test_iso, mem=8, vga="vmware", verbose=False)
    try:
        vm.start(extra=("-cpu", "pentium,-apic"))
        vm.select_boot_mode("vbe")
        assert vm.wait_for_serial("[mem ] desktop:"), vm.serial()
        assert "firmware framebuffer" in vm.serial() and "[dispi]" not in vm.serial()
        vm.key("ctrl", "alt", "t")
        assert vm.wait_for_serial("[page] shell.elf"), vm.serial()
        vm.run_program("fpu")
    finally:
        vm.stop()
        vm.cleanup()
    print("8 MiB Pentium: BIOS VBE desktop and PTY without DISPI: OK")

    for mode, mem, geometry in (("vbe800", 8, "800x600x32"), ("rgb565", 16, "1024x768x16")):
        vm = Ciel(args.iso, mem=mem, verbose=False)
        try:
            vm.start()
            vm.select_boot_mode(mode)
            assert vm.wait_for_serial("[mem ] desktop:"), vm.serial()
            assert f"[gfx ] {geometry} back buffer" in vm.serial(), vm.serial()
        finally:
            vm.stop()
            vm.cleanup()
    print("Firmware display modes: XRGB8888 and RGB565: OK")

    # Let the menu expire. The VMware adapter can return a plausible DISPI
    # ID even though its first PCI BAR is an I/O port, not video memory.
    for mem, vga, geometry in ((256, "vmware", None),
                               (8, "vmware", "800x600x32"),
                               (16, "cirrus", "1024x768x16"),
                               (8, "std", "800x600x32")):
        vm = Ciel(args.iso, mem=mem, vga=vga, verbose=False)
        try:
            vm.start()
            assert vm.wait_for_serial("[mem ] desktop:"), vm.serial()
            if geometry:
                assert f"[gfx ] {geometry} back buffer" in vm.serial(), vm.serial()
            else:
                # No EDID on the SVGA model. BIOS mode lists vary by version.
                match = re.search(r"\[gfx \] (\d+)x(\d+)x32 back buffer", vm.serial())
                assert match, vm.serial()
                w, h = map(int, match.groups())
                assert 1024 < w <= 1280 and h <= 800 and abs(w * 9 - h * 16) <= h // 2, (w, h)
            assert ("firmware framebuffer" in vm.serial()) == (vga != "std")
            if vga == "vmware":
                vm.key("ctrl", "alt", "t")
                assert vm.wait_for_serial("[page] shell.elf"), vm.serial()
                vm.run_program("cat", args="/system/live.id")
        finally:
            vm.stop()
            vm.cleanup()
    print("Automatic display selection: VMware SVGA, Cirrus and standard VGA: OK")

    # Force a rejected 800x600 resource without limiting the legacy VGA BAR.
    vm = Ciel(args.iso, mem=8, vga="none", verbose=False)
    try:
        vm.start(extra=("-device", "virtio-vga,max_hostmem=1M"))
        assert vm.wait_for_serial("[mem ] desktop:"), vm.serial()
        assert "scanout failed, restoring linear framebuffer" in vm.serial(), vm.serial()
        vm.key("ctrl", "shift", "esc")
        assert vm.wait_for_serial("'Task Manager'"), vm.serial()
    finally:
        vm.stop()
        vm.cleanup()

    for limited in (False, True):
        vm = Ciel(args.iso, mem=8, vga="none", verbose=False)
        try:
            device = "virtio-gpu-pci" + (",max_hostmem=1M" if limited else "")
            vm.start(extra=("-device", device))
            if limited:
                assert vm.wait_for_serial("[tty] text console ready"), vm.serial()
                assert "standalone scanout lost" in vm.serial(), vm.serial()
            else:
                assert vm.wait_for_serial("[mem ] desktop:"), vm.serial()
                assert "[vgpu] 2D scanout" in vm.serial(), vm.serial()
                vm.key("ctrl", "alt", "t")
                assert vm.wait_for_serial("[page] shell.elf"), vm.serial()
            assert "standalone PCI display" in vm.serial() and "KERNEL PANIC" not in vm.serial()
        finally:
            vm.stop()
            vm.cleanup()
    print("Standalone VirtIO GPU without VGA and rejected resource fallback: OK")

    # Vary the preferred timing, RAM and video memory independently.
    for mem, monitor, vram, expected in (
        (64, (1920, 1080), 16, "1920x1080"),
        (64, (1280, 720), 16, "1280x720"),
        (16, (1920, 1080), 16, "1280x720"),
        (64, (1920, 1080), 4, "1280x720"),
    ):
        vm = Ciel(args.iso, mem=mem, vga="none", verbose=False)
        try:
            w, h = monitor
            vm.start(extra=("-device", f"VGA,xres={w},yres={h},vgamem_mb={vram}"))
            assert vm.wait_for_serial("[mem ] desktop:"), vm.serial()
            assert f"[gfx ] {expected}x32 back buffer" in vm.serial(), vm.serial()
            if expected == "1920x1080":
                vm.key("ctrl", "alt", "t")
                assert vm.wait_for_serial("[page] shell.elf"), vm.serial()
                vm.run_program("cat", args="/system/live.id")
        finally:
            vm.stop()
            vm.cleanup()
    print("Monitor preference, desktop RAM and video memory: OK")

    # Check the profile round trip, rejection of unlisted timings, and
    # Settings keeping a selection pending until Apply is activated.
    adapters = [("std", 8), ("virtio", 8), ("vmware", 256)]
    video = subprocess.run(["qemu-system-i386", "-vga", "help"], text=True,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if re.search(r"^qxl\s", video.stdout, re.M):
        adapters.append(("qxl", 8))
    for vga, mem in adapters:
        vm = Ciel(args.test_iso, mem=mem, vga=vga, verbose=False)
        try:
            vm.start()
            assert vm.wait_for_serial("[mem ] desktop:"), vm.serial()
            vm.key("ctrl", "alt", "t")
            assert vm.wait_for_serial("[page] shell.elf"), vm.serial()
            log = vm.run_program("displayprobe")
            assert "applied 640x480x32" in log, log
            assert ("applied 640x480x16" in log) == (vga != "vmware"), log
            if vga == "qxl":
                assert "on 1b36:0100" in vm.serial(), vm.serial()
            if vga == "virtio":
                assert "[vgpu] 2D scanout 640x480" in log and "[vgpu] 2D scanout 800x600" in log, log
                assert "scanout failed" not in vm.serial(), vm.serial()
            vm.line("settings")
            assert vm.wait_for_serial("'Settings'"), vm.serial()
            start = len(vm.serial())
            vm.key("ctrl", "r")
            assert vm.wait_for_serial("'Display'", start=start), vm.serial()
            for key in ("ret", "end", "ret", "tab"):
                vm.key(key)
            if vga != "vmware":
                vm.key("ret")
                vm.key("end")
                vm.key("ret")
                vm.key("tab")
            # Switching focus must not lose the original pending selection.
            vm.key("meta_l", "i")
            assert vm.wait_for_serial("activated window 2 'Settings'", start=start), vm.serial()
            vm.key("ctrl", "r")
            assert vm.wait_for_serial("activated window 3 'Display'", start=start), vm.serial()
            assert "applied" not in vm.serial()[start:]
            vm.key("ret")
            bpp = 32 if vga == "vmware" else 16
            assert vm.wait_for_serial(f"[gfx ] applied 640x480x{bpp}", start=start), vm.serial()
            vm.key("esc")
            assert vm.wait_for_serial("closed window 3 'Display'", start=start), vm.serial()
            assert vm.serial()[start:].count("opened window") == 1, vm.serial()
            vm.key("esc")
            assert vm.wait_for_serial("closed window 2 'Settings'", start=start), vm.serial()
            vm.line("settings network")
            assert vm.wait_for_serial("opened window 4 'Network'", start=start), vm.serial()
            vm.key("esc")
            assert vm.wait_for_serial("closed window 4 'Network'", start=start), vm.serial()
            vm.run_program("cat", args="/system/live.id")
        finally:
            vm.stop()
            vm.cleanup()
    print("Live display profiles and Settings Apply on DISPI, VirtIO GPU and SVGA II: OK")

    for mem, vga in ((4, "std"), (16, "none")):
        vm = Ciel(args.iso, mem=mem, vga=vga, verbose=False)
        try:
            vm.start()
            ready = "[tty] text console ready"
            assert vm.wait_for_serial(ready), vm.serial()
            if mem == 4:
                assert "[root] root=live:" in vm.serial(), vm.serial()
                marker = vm.serial().split("root=live:", 1)[1][:32]
                assert marker in vm.run_program("cat", args="/system/live.id")
                assert "[boot] WARN" in vm.serial(), vm.serial()
                vm.cmd("eject", device="ide1-cd0", force=True)
                start = len(vm.serial())
                vm.line("run /system/bin/cat.elf /system/docs/help.txt")
                vm.line("desktop")
                vm.line("shutdown")
                assert vm.proc.wait(timeout=10) == 0, vm.serial()
                assert "ring 3 exit status 0" not in vm.serial()[start:], vm.serial()
            else:
                start = len(vm.serial())
                vm.line("desktop")
                assert vm.wait_for_serial(ready, start=start), vm.serial()
            assert "desktop starting" not in vm.serial()
        finally:
            vm.stop()
            vm.cleanup()
    print("BIOS self-test, 4 MiB boot and unsupported display fallback: OK")


if __name__ == "__main__":
    main()
