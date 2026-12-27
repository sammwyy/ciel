"""Exercise each hardware seed path in isolation, using only the public SDK."""
import sys

from qemu_test import Ciel


def probe(iso, cpu, label, extra=(), expected=""):
    vm = Ciel(iso, mem=8, verbose=False)
    try:
        vm.start(extra=["-cpu", cpu, *extra])
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("text console ready"), vm.serial()
        if "-device" in extra:
            assert "VirtIO entropy source ready" in vm.serial(), vm.serial()
        vm.run_program("cryptoprobe", args=expected)
        print(f"8 MiB libcrypto: {label}: OK")
    finally:
        vm.stop()
        vm.cleanup()


if __name__ == "__main__":
    iso = sys.argv[1]
    rng = "virtio-rng-pci,disable-modern=on"
    probe(iso, "max,-rdrand", "RDSEED only")
    probe(iso, "max,-rdseed", "RDRAND only")
    probe(iso, "pentium", "no hardware source", expected="none")
    probe(iso, "pentium", "short VirtIO completions",
          ["-device", rng + ",max-bytes=16,period=4"])
    probe(iso, "pentium", "reject a stuck VirtIO source",
          ["-object", "rng-random,id=zero,filename=/dev/zero", "-device", rng + ",rng=zero"],
          expected="stuck")
