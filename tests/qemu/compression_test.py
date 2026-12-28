"""Exercise the optional anonymous page pool and process cleanup twice."""
import sys

from qemu_test import Ciel


if __name__ == "__main__":
    vm = Ciel(sys.argv[1], mem=4, verbose=False)
    try:
        vm.start(extra=("-cpu", "pentium,-apic", "-nic", "none"))
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("text console ready", 20), vm.serial()
        for _ in range(2):
            log = vm.run_program("compression")
            print(next(line for line in log.splitlines() if line.startswith("pressure:")))
    finally:
        vm.stop()
        vm.cleanup()
