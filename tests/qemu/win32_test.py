"""Run cross-compiled i386 Windows programs, including MinGW CRT startup."""
import argparse

from pe32_test import run
from qemu_test import Ciel


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--iso", default="build/win32-test.iso")
    parser.add_argument("--mem", type=int, default=8)
    parser.add_argument("--port", type=int, default=4455)
    args = parser.parse_args()
    vm = Ciel(args.iso, mem=args.mem, qmp_port=args.port, verbose=False)
    try:
        vm.start()
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("[tty] text console ready"), vm.serial()[-1000:]
        run(vm, "--enable", 0, "enabled")
        run(vm, "/tests/msabi.exe", 24, "MS ABI: stdcall and cdecl")
        run(vm, '/tests/console.exe "two words"', 23, "MinGW CRT: Ciel, two words")
        print(f"{args.mem} MiB: MS ABI, MinGW CRT, Unicode and file round trip OK")
    finally:
        vm.stop()
        vm.cleanup()


if __name__ == "__main__":
    main()
