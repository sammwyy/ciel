#!/usr/bin/env python3
"""Verify CPU-bound processes cannot monopolize the text console."""

import argparse

from qemu_test import Ciel


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--iso", default="build/ciel-test.iso")
    parser.add_argument("--mem", type=int, default=16)
    parser.add_argument("--cpus", type=int, default=1)
    args = parser.parse_args()

    vm = Ciel(args.iso, mem=args.mem, cpus=args.cpus, verbose=False)
    try:
        vm.start()
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("[tty] text console ready", timeout=30), vm.serial()
        if args.cpus > 1:
            assert "[smp ] cpu apic=" in vm.serial(), vm.serial()

        first, = vm.start_jobs("run /tests/spin.elf &", "spinner started")
        second, = vm.start_jobs("run /tests/spin.elf &", "spinner started")
        vm.run_program("hello", status=17)
        vm.kill_job(first)
        vm.kill_job(second)

        reader, = vm.start_jobs("run /system/bin/echo.elf", "ring3: type a line>")
        vm.key("ctrl", "c")
        assert vm.wait_for_serial(f"killed pid {reader}"), vm.serial()
        vm.run_program("cat", args="/system/docs/README.txt")
        if args.cpus > 1:
            cpus = {
                int(line.split("(cpu ")[1].split(")")[0])
                for line in vm.serial().splitlines()
                if "entering ring 3 at" in line and "(cpu " in line
            }
            assert len(cpus) >= 2, f"expected Ring-3 across >=2 CPUs, got {sorted(cpus)}"
        print(f"{args.mem} MiB, {args.cpus} CPU preemptive processes and TTY: OK")
    finally:
        vm.stop()
        vm.cleanup()


if __name__ == "__main__":
    main()
