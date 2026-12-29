"""SeaBIOS 32-bit APM entry and ACPI exclusion, without a writable disk."""
import sys

from qemu_test import Ciel


def check(iso, acpi):
    vm = Ciel(iso, mem=4, verbose=False)
    try:
        vm.start(extra=["-machine", "acpi=" + ("on" if acpi else "off"),
                        "-cpu", "pentium", "-nic", "none"])
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("text console ready", 12)
        if acpi:
            assert "apm:bios" not in vm.serial() and "power/apm.ko" not in vm.serial()
        else:
            assert "[apm ] BIOS 1.2 protected interface, AC=1" in vm.serial()
            assert vm.wait_for_serial("[batt] source=3 packs=0 flags=30 level=0", 6)
            assert "power/acpi.ko" not in vm.serial()
            vm.line("shutdown")
            # With the chipset ACPI block disabled, SeaBIOS may halt
            # instead of terminating QEMU. Do not claim physical power loss.
            assert vm.wait_for_serial("[apm ] requesting system off", 5)
        print("4 MiB Pentium:", "ACPI excludes APM" if acpi else
              "SeaBIOS protected APM status and shutdown request", "OK")
    except Exception:
        print(vm.serial()[-1600:])
        raise
    finally:
        vm.stop()
        vm.cleanup()


if __name__ == "__main__":
    check(sys.argv[1], False)
    check(sys.argv[1], True)
