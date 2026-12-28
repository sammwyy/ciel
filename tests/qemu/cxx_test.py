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
        print("4 MiB Pentium: worker TLS, C++ containers, exceptions and cleanup: OK")
        if "--unicode" in sys.argv[2:]:
            vm.run_program("unicode")
            print("4 MiB Pentium: Unicode categories, widths and case conversion: OK")
    finally:
        vm.stop()
        vm.cleanup()
