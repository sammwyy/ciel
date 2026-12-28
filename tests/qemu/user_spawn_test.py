#!/usr/bin/env python3
"""Exercise userspace spawn, wait, ownership and orphan reaping."""

import argparse

from qemu_test import Ciel


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--iso", default="build/ciel-test.iso")
    parser.add_argument("--mem", type=int, default=16)
    args = parser.parse_args()

    vm = Ciel(args.iso, mem=args.mem, verbose=False)
    try:
        vm.start()
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("[tty] text console ready", timeout=30), vm.serial()

        vm.run_program("spawn_badarg")
        start = len(vm.serial())
        vm.line("run /tests/views.elf")
        assert vm.wait_for_serial("ring 3 exit status 0\n", start=start), vm.serial()[start:]
        assert "ring 3 exit status 22\n" in vm.serial()[start:], vm.serial()[start:]
        assert "ring 3 exit status 142\n" in vm.serial()[start:], vm.serial()[start:]
        print("Inherited budget, child fault containment and allocation rollback: OK")
        start = len(vm.serial())
        vm.line("run /tests/ranges.elf")
        assert vm.wait_for_serial("ring 3 exit status 0\n", start=start), vm.serial()[start:]
        assert "ring 3 exit status 25\n" in vm.serial()[start:], vm.serial()[start:]
        vm.run_program("signals")
        start = len(vm.serial())
        vm.line("run /tests/signals.elf resize")
        assert vm.wait_for_serial("ring 3 exit status 0\n", start=start), vm.serial()[start:]
        assert "ring 3 exit status 24\n" in vm.serial()[start:], vm.serial()[start:]
        for mode in ("read", "spin", "restart"):
            start = len(vm.serial())
            vm.line("run /tests/signals.elf " + mode)
            assert vm.wait_for_serial("waiting for interrupt", start=start), vm.serial()[start:]
            vm.key("ctrl", "c")
            if mode == "restart":
                vm.line("x")
            assert vm.wait_for_serial("ring 3 exit status 0\n", start=start), vm.serial()[start:]
        start = len(vm.serial())
        vm.line("run /tests/runtime.elf")
        assert vm.wait_for_serial("ring 3 exit status 0\n", start=start), vm.serial()[start:]
        assert "ring 3 exit status 23\n" in vm.serial()[start:], vm.serial()[start:]
        vm.line("run /tests/multi.elf")
        assert vm.wait_for_serial("both children collected"), vm.serial()

        command = "run /tests/spawn.elf /tests/spin.elf 130 &"
        _, child = vm.start_jobs(command, "spinner started")
        vm.kill_job(child)
        assert vm.wait_for_serial("parent collected child"), vm.serial()

        parent, child = vm.start_jobs(command, "spinner started")
        vm.kill_job(parent)
        vm.kill_job(child)
        vm.line(f"reap {child}")
        vm.run_program("hello", status=17)
        print(f"{args.mem} MiB userspace spawn, wait and orphan cleanup: OK")
    finally:
        vm.stop()
        vm.cleanup()


if __name__ == "__main__":
    main()
