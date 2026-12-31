"""Run cross-compiled i386 Windows programs, including MinGW CRT startup."""
import argparse

from pe32_test import command, run
from qemu_test import Ciel


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--iso", default="build/win32-test.iso")
    parser.add_argument("--mem", type=int, default=8)
    parser.add_argument("--port", type=int, default=4455)
    parser.add_argument("--png", action="store_true")
    args = parser.parse_args()
    vm = Ciel(args.iso, mem=args.mem, qmp_port=args.port, verbose=False)
    try:
        vm.start()
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("[tty] text console ready"), vm.serial()[-1000:]
        run(vm, "--enable", 0, "enabled")
        run(vm, "/tests/msabi.exe", 24, "MS ABI: stdcall and cdecl")
        run(vm, '/tests/console.exe "two words"', 23, "MinGW CRT: Ciel, two words")
        run(vm, "/tests/drawing.exe", 25, "GDI: drawing and bitmap copy OK")
        run(vm, "/tests/profile.exe", 27, "HKCU: saved")
        run(vm, "/tests/profile.exe read", 28, "HKCU: read and removed")
        run(vm, "/tests/devices.exe", 29, "WinMM: PCM drained")
        run(vm, "/tests/surfaces.exe", 30, "DirectDraw: surface copy OK")
        if args.png:
            command(vm, "winrun /tests/repair.exe < /tests/damaged.png > /tmp/fixed.png", 0)
            run(vm, "/tests/verify.exe", 31, "png-fix-itxt: byte-exact repair")
            print("External png-fix-itxt.exe: corrected PNG matches byte for byte")
        vm.line("desktop")
        assert vm.wait_for_serial("[mem ] desktop:", 10), vm.serial()[-1200:]
        start = len(vm.serial())
        vm.key("ctrl", "alt", "t")
        assert vm.wait_for_serial("[page] shell.elf", 8, start), vm.serial()[-1200:]
        start = len(vm.serial())
        vm.line("winrun /tests/controls.exe")
        assert vm.wait_for_serial("'Resource test'", 8, start), vm.serial()[start:]
        vm.key("alt", "f4")
        assert vm.wait_for_serial("ring 3 exit status 26", 8, start), vm.serial()[start:]
        assert "Resource test" in vm.serial()[start:] and "PE dialog" in vm.serial()[start:]
        print(f"{args.mem} MiB: MS ABI, MinGW CRT, Unicode, GDI, controls, resources, "
              "registry, TCP, PCM and DirectDraw OK")
    finally:
        vm.stop()
        vm.cleanup()


if __name__ == "__main__":
    main()
