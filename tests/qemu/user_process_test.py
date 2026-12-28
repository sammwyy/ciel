#!/usr/bin/env python3
"""Check fault recovery, syscall isolation and the transition to graphics."""

import argparse

from qemu_test import Ciel


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--iso", default="build/ciel-test.iso")
    args = parser.parse_args()
    vm = Ciel(args.iso, mem=8, verbose=False)
    try:
        vm.start(extra=["-device", "virtio-rng-pci,disable-modern=on"])
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("[tty] text console ready"), vm.serial()

        # Unmapped page, text write and privileged I/O.
        for name, trap in (("fault", 14), ("textwrite", 14), ("io", 13)):
            log = vm.run_program(name, status=128 + trap)
            assert f"user exception {trap}" in log, log

        # The first process leaves XMM1 dirty; its successor must see zero.
        for probe in ("fpu", "fpu", "badptr", "df", "fdtest", "actionsprobe", "pcm_demo", "threads"):
            vm.run_program(probe)
        log = vm.run_program("archives", args="aes")
        assert "libdeflate.so.1" in log and "libcrypto.so.1" in log, log
        print("ZIP, AES-256 and TAR: all codecs, limits and descriptor offsets: OK")
        vm.run_program("datalibs")
        print("Static libini, libjson, libxml and libfont in ring 3: OK")

        vm.line("run /system/bin/echo.elf")
        assert vm.wait_for_serial("ring3: type a line>"), vm.serial()
        vm.line("hello process")
        assert vm.wait_for_serial("ring3 echo: hello process"), vm.serial()

        vm.line("desktop")
        assert vm.wait_for_serial("desktop starting"), vm.serial()
        print("Process isolation, filesystem, PCM, TTY and desktop handoff: OK")
    finally:
        vm.stop()
        vm.cleanup()


if __name__ == "__main__":
    main()
