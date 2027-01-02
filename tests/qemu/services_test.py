#!/usr/bin/env python3
"""Verify Ring-3 desktop decoupling, service supervision, crash restart and manual kill."""

import argparse
import re
import time

from qemu_test import Ciel


def test_desktop_and_manual_kill(iso, mem):
    vm = Ciel(iso, mem=mem, verbose=False)
    try:
        vm.start()
        assert vm.wait_for_serial("[mem ] desktop:", 30), vm.serial()
        boot_log = vm.serial()
        assert "started service supervisor /system/bin/svcmgr.elf (pid=1)" in boot_log, boot_log
        assert "started desktop (pid=2, restarts=0)" in boot_log, boot_log
        assert "Ring-3 desktop active" in boot_log, boot_log

        vm.key("ctrl", "alt", "t")
        assert vm.wait_for_serial("[page] shell.elf", 10), vm.serial()
        time.sleep(0.35)

        # 1. Clean shutdown via 'service stop desktop': SIGTERM, no restart, text console handoff.
        start = len(vm.serial())
        vm.line("service stop desktop")
        assert vm.wait_for_serial("shutting down cleanly (signal=1 logout=0)", 8, start), vm.serial()[start:]
        assert vm.wait_for_serial("desktop stopped cleanly", 8, start), vm.serial()[start:]
        assert vm.wait_for_serial("Text console ready", 8, start), vm.serial()[start:]
        time.sleep(0.6)
        assert "started desktop" not in vm.serial()[start:], vm.serial()[start:]

        # 2. Bring desktop back up dynamically from the text console.
        start = len(vm.serial())
        vm.line("service start desktop")
        assert vm.wait_for_serial("Ring-3 desktop active", 10, start), vm.serial()[start:]
        m = re.search(r"started desktop \(pid=(\d+), restarts=0\)", vm.serial()[start:])
        assert m, vm.serial()[start:]
        new_pid = int(m.group(1))

        # 3. Manual kill <desktop_pid> must NOT auto-restart and must hand off to text console.
        vm.key("ctrl", "alt", "t")
        assert vm.wait_for_serial("'Terminal'", 8, start), vm.serial()[start:]
        time.sleep(0.4)
        start2 = len(vm.serial())
        vm.line(f"kill {new_pid}")
        assert vm.wait_for_serial("desktop killed manually", 8, start2), vm.serial()[start2:]
        assert vm.wait_for_serial("Text console ready", 8, start2), vm.serial()[start2:]
        time.sleep(0.8)
        assert "started desktop" not in vm.serial()[start2:], vm.serial()[start2:]

        # 4. Restart cleanly again after manual kill.
        start3 = len(vm.serial())
        vm.line("service start desktop")
        assert vm.wait_for_serial("Ring-3 desktop active", 10, start3), vm.serial()[start3:]
        print(f"{mem} MiB Ring-3 desktop stop/start and manual-kill safe handoff: OK")
    finally:
        vm.stop()
        vm.cleanup()


def test_crash_auto_restart(test_iso, mem):
    vm = Ciel(test_iso, mem=mem, verbose=False)
    try:
        vm.start()
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("text console ready", 30), vm.serial()
        boot_log = vm.serial()
        assert "started service supervisor /system/bin/svcmgr.elf (pid=1, text)" in boot_log, boot_log
        assert "started desktop" not in boot_log, boot_log

        # Add a crashing service via /config/services.conf, reload, and start it.
        vm.line("mkdir /config")
        vm.line("echo [crashprobe] > /config/services.conf")
        vm.line("echo exec=/tests/fault.elf >> /config/services.conf")
        vm.line("echo restart=on-crash >> /config/services.conf")
        vm.line("echo enabled=no >> /config/services.conf")
        start = len(vm.serial())
        vm.line("service reload")
        assert vm.wait_for_serial("ring 3 exit status 0\n", 8, start), vm.serial()[start:]

        start = len(vm.serial())
        vm.line("service start crashprobe")
        assert vm.wait_for_serial("crashprobe crashed", 10, start), vm.serial()[start:]
        assert vm.wait_for_serial("restarts=1", 10, start), vm.serial()[start:]
        assert vm.wait_for_serial("crashprobe crash-loop limit reached", 15, start), vm.serial()[start:]

        # Same unified kernel in text mode can launch desktop later without recompiling.
        start = len(vm.serial())
        vm.line("service start desktop")
        assert vm.wait_for_serial("Ring-3 desktop active", 10, start), vm.serial()[start:]
        print(f"{mem} MiB text-only boot, crash auto-restart/limit and late desktop start: OK")
    finally:
        vm.stop()
        vm.cleanup()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--iso", default="build/ciel.iso")
    parser.add_argument("--test-iso", default="build/ciel-test.iso")
    parser.add_argument("--mem", type=int, default=8)
    args = parser.parse_args()
    test_desktop_and_manual_kill(args.iso, args.mem)
    test_crash_auto_restart(args.test_iso, args.mem)


if __name__ == "__main__":
    main()
