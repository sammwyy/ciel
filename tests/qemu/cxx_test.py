"""Run the opt-in C++ image without adding a Clang dependency to make check."""
import sys

from qemu_test import Ciel


if __name__ == "__main__":
    vm = Ciel(sys.argv[1], mem=4, verbose=False)
    try:
        vm.start(extra=("-cpu", "pentium,-apic", "-nic", "none"))
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("text console ready", 20), vm.serial()
        vm.run_program("threads")
        vm.run_program("except")
        print("4 MiB Pentium: worker TLS, typed catches, rethrow and cleanup: OK")
    finally:
        vm.stop()
        vm.cleanup()
