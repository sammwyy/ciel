#!/usr/bin/env python3
"""Run real i386 entry points through the installed winrun command."""

import argparse
import re

from qemu_test import Ciel


def command(vm, line, status, marker=""):
    start = len(vm.serial())
    vm.line(line)
    assert vm.wait_for_serial(f"ring 3 exit status {status}\n", 8, start), vm.serial()[start:]
    log = vm.serial()[start:]
    result = re.search(r"ring 3 exit status (-?\d+)\n", log)
    assert result and int(result[1]) == status and marker in log, log
    return log


def run(vm, args, status, marker):
    return command(vm, "winrun " + args, status, marker)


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
        disabled = "PE32 (Windows) executables are disabled on this system"
        log = run(vm, "/tests/hello.exe", 126, disabled)
        assert "TEB OK" not in log and "libkernel32.so" not in log, log
        command(vm, "/tests/hello.exe", 126, disabled)
        command(vm, "winrun", 0, "kernel32.dll")
        run(vm, "--enable", 0, "enabled")
        run(vm, "/tests/hello.exe", 42, "PE32 native: TEB OK")
        command(vm, "cp /tests/hello.exe /tmp/test", 0)
        command(vm, "cp /tests/hello.exe /tmp/test.exe", 0)
        command(vm, "cp /tests/hello.elf /tmp/test.elf", 0)
        command(vm, "cp /tests/dialog.exe /tmp/sample.bin", 0)
        vm.line("cd /tmp")
        command(vm, "./test", 42, "PE32 native: TEB OK")
        command(vm, "./test.exe", 42, "PE32 native: TEB OK")
        command(vm, "./test.elf", 17, "hello from an isolated ELF")
        run(vm, "/tests/crt.exe", 7, "PE32 CRT: relocated")
        run(vm, "--trace /tests/exports.exe", 42, "resolved Sample.dll!#7")
        run(vm, "/tests/dialog.exe", 1, "PE32 dialog: Native Ciel window")
        run(vm, "/tests/fixed.exe", 1, "relocatable PE32 required")
        run(vm, "/tests/missing.exe", 1, "unimplemented KERNEL32.dll!NotImplemented")
        run(vm, "/tests/hello.elf", 1, "invalid PE32 image")
        run(vm, "--disable", 0, "disabled")
        command(vm, "./test", 126, disabled)
        vm.line("desktop")
        assert vm.wait_for_serial("[mem ] desktop:"), vm.serial()[-1000:]
        start = len(vm.serial())
        vm.key("ctrl", "alt", "t")
        assert vm.wait_for_serial("[page] shell.elf", start=start), vm.serial()[start:]
        vm.line("open /tests/dialog.exe")
        assert vm.wait_for_serial("'WinRun - Execution disabled'", 8, start), vm.serial()[start:]
        vm.key("ret")
        assert vm.wait_for_serial("'WinRun Settings'", 8, start), vm.serial()[start:]
        vm.key("spc")
        vm.key("ctrl", "s")
        assert vm.wait_for_serial("ring 3 exit status 126\n", 8, start), vm.serial()[start:]
        assert "'PE32 dialog'" not in vm.serial()[start:]
        start = len(vm.serial())
        vm.line("open /tests/dialog.exe")
        assert vm.wait_for_serial("'PE32 dialog'", 8, start), vm.serial()[start:]
        vm.key("ret")
        assert vm.wait_for_serial("ring 3 exit status 1\n", 8, start), vm.serial()[start:]
        # Edit both rules in the standalone panel. The new magic no longer
        # matches MZ, so the next launch must use the custom extension.
        start = len(vm.serial())
        vm.line("winrun")
        assert vm.wait_for_serial("'WinRun Settings'", 8, start), vm.serial()[start:]
        vm.key("ctrl", "tab")
        vm.type(",bin")
        vm.key("tab")
        vm.key("ctrl", "a")
        vm.type("abcd")
        vm.key("ctrl", "tab")
        vm.key("down")
        vm.key("ctrl", "tab")
        vm.key("ctrl", "s")
        assert vm.wait_for_serial("ring 3 exit status 0\n", 8, start), vm.serial()[start:]
        start = len(vm.serial())
        vm.line("open /tmp/sample.bin")
        assert vm.wait_for_serial("'PE32 dialog'", 8, start), vm.serial()[start:]
        vm.key("ret")
        assert vm.wait_for_serial("ring 3 exit status 1\n", 8, start), vm.serial()[start:]
        print(f"{args.mem} MiB PE32 execution, bridges, DLL exports and errors: OK")
    finally:
        vm.stop()
        vm.cleanup()


if __name__ == "__main__":
    main()
