#!/usr/bin/env python3
"""Check BIOS self-test and fallback when RAM or graphics are unavailable."""

import argparse

from qemu_test import Ciel


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--iso", default="build/ciel.iso")
    parser.add_argument("--test-iso", default="build/ciel-test.iso")
    args = parser.parse_args()

    vm = Ciel(args.test_iso, mem=16, verbose=False)
    try:
        vm.start()
        vm.select_boot_mode("selftest")
        assert vm.wait_for_serial("self-test passed"), vm.serial()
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
    for mem, vga, geometry in ((16, "vmware", "1024x768x32"),
                               (8, "vmware", "800x600x32"),
                               (16, "cirrus", "1024x768x16"),
                               (8, "std", "800x600x32")):
        vm = Ciel(args.iso, mem=mem, vga=vga, verbose=False)
        try:
            vm.start()
            assert vm.wait_for_serial("[mem ] desktop:"), vm.serial()
            assert f"[gfx ] {geometry} back buffer" in vm.serial(), vm.serial()
            assert ("firmware framebuffer" in vm.serial()) == (vga != "std")
            if vga == "vmware":
                vm.key("ctrl", "alt", "t")
                assert vm.wait_for_serial("[page] shell.elf"), vm.serial()
                vm.run_program("cat", args="/system/live.id")
        finally:
            vm.stop()
            vm.cleanup()
    print("Automatic display selection: VMware SVGA, Cirrus and standard VGA: OK")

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
