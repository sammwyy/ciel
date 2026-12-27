"""Recover a wrapped document after terminating an editor with unsaved changes."""
import sys
import time

from qemu_test import Ciel, finish_portal


def run(iso):
    vm = Ciel(iso, mem=8, verbose=False)
    try:
        vm.start()
        assert vm.wait_for_serial("desktop starting")
        vm.key("ctrl", "alt", "t")
        assert vm.wait_for_serial("[page] shell.elf")
        vm.run_program("documents", args="draft")
        pid, = vm.start_jobs("edit /tmp/draft.txt &", "'Text Editor'")
        vm.key("ctrl", "w")
        vm.key("down")
        vm.key("x")
        vm.key("y")
        vm.key("ctrl", "t")
        vm.type("secondz")
        vm.key("ctrl", "shift", "tab")
        vm.key("ctrl", "z")  # undo y in the wrapped first document
        vm.key("ctrl", "tab")
        vm.key("ctrl", "z")  # undo z in the second
        vm.key("ctrl", "shift", "w")
        vm.key("esc")  # cancel the tab close
        time.sleep(4)  # Wait past the three-second snapshot interval.
        vm.key("alt", "tab")
        vm.kill_job(pid)
        vm.start_jobs("edit", "'Text Editor'")
        start = len(vm.serial())
        vm.key("ctrl", "s")
        assert vm.wait_for_serial("'Save as'", 5, start), vm.serial()[start:]
        finish_portal(vm, "recovered.txt")
        time.sleep(.3)
        vm.key("ctrl", "shift", "w")
        start = len(vm.serial())
        vm.key("ctrl", "s")
        assert vm.wait_for_serial("'Save as'", 5, start), vm.serial()[start:]
        finish_portal(vm, "other.txt")
        time.sleep(.3)
        start = len(vm.serial())
        vm.key("alt", "f4")
        assert vm.wait_for_serial("ring 3 exit status 0\n", 5, start)
        vm.run_program("documents", args="recovered", status=75)
        vm.start_jobs("edit", "'Text Editor'")
        start = len(vm.serial())
        vm.key("alt", "f4")
        assert vm.wait_for_serial("ring 3 exit status 0\n", 5, start)
        print("8 MiB tab undo, close cancellation, two recovered drafts and preserved original: OK")
    finally:
        vm.stop()
        vm.cleanup()


if __name__ == "__main__":
    run(sys.argv[1])
