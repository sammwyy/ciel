#!/usr/bin/env python3
"""Run real i386 entry points through the installed winrun command."""

import argparse
import re

from qemu_test import Ciel


def run(vm, args, status, marker):
    start = len(vm.serial())
    vm.line("winrun " + args)
    assert vm.wait_for_serial("ring 3 exit status ", 8, start), vm.serial()[start:]
    log = vm.serial()[start:]
    result = re.search(r"ring 3 exit status (-?\d+)\n", log)
    assert result and int(result[1]) == status and marker in log, log
    return log


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--iso", default="build/ciel-test.iso")
    parser.add_argument("--mem", type=int, default=8)
    args = parser.parse_args()
    vm = Ciel(args.iso, mem=args.mem, verbose=False)
    try:
        vm.start()
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("[tty] text console ready"), vm.serial()
        log = run(vm, "--info /tests/hello.exe", 0, "KERNEL32.dll!WriteFile")
        assert "libkernel32.so" not in log and "TEB OK" not in log, log
        run(vm, "/tests/hello.exe", 42, "PE32 native: TEB OK")
        run(vm, "/tests/crt.exe", 7, "PE32 CRT: relocated")
        run(vm, "--trace /tests/exports.exe", 42, "resolved Sample.dll!#7")
        run(vm, "/tests/dialog.exe", 1, "PE32 dialog: Native Ciel window")
        run(vm, "/tests/fixed.exe", 1, "relocatable PE32 required")
        run(vm, "/tests/missing.exe", 1, "unimplemented KERNEL32.dll!NotImplemented")
        run(vm, "/tests/hello.elf", 1, "invalid PE32 image")
        vm.line("desktop")
        assert vm.wait_for_serial("[mem ] desktop:"), vm.serial()[-1000:]
        start = len(vm.serial())
        vm.key("ctrl", "alt", "t")
        assert vm.wait_for_serial("[page] shell.elf", start=start), vm.serial()[start:]
        vm.line("open /tests/dialog.exe")
        assert vm.wait_for_serial("'PE32 dialog'", 8, start), vm.serial()[start:]
        vm.key("ret")
        assert vm.wait_for_serial("ring 3 exit status 1\n", 8, start), vm.serial()[start:]
        print(f"{args.mem} MiB PE32 execution, bridges, DLL exports and errors: OK")
    finally:
        vm.stop()
        vm.cleanup()


if __name__ == "__main__":
    main()
