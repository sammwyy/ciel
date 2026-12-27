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
        log = vm.run_program("sharedcrypto")
        assert "libcrypto.so.1" in log and "libtls.so.1" not in log, log
        if expected == "features 7":
            # A single vector need not cross a timer preemption mid-round.
            for program in ("cryptoprobe", "sharedcrypto"):
                vm.run_program(program, args="preempt")
        if expected == "none" or cpu == "max,+sha-ni":
            for program in ("cryptoprobe", "sharedcrypto"):
                vm.run_program(program, args="extended")
            print(f"8 MiB {cpu}: SHA-3, BLAKE2b, Argon2id, Ed25519 and X25519: OK")
        print(f"8 MiB libcrypto: {label}: OK")
    finally:
        vm.stop()
        vm.cleanup()


if __name__ == "__main__":
    iso = sys.argv[1]
    rng = "virtio-rng-pci,disable-modern=on"
    probe(iso, "max,-rdrand", "RDSEED only")
    probe(iso, "max,-rdseed", "RDRAND only")
    probe(iso, "max,+sha-ni", "AES-NI, PCLMUL and SHA-NI", expected="features 7")
    probe(iso, "max,+sha-ni,-avx2", "SHA-NI with FXSAVE", expected="features 7")
    probe(iso, "max,+sha-ni,-ssse3", "masked SSSE3", expected="features 0")
    probe(iso, "max,+sha-ni,-sse4.1", "PCLMUL only", expected="features 2")
    probe(iso, "max,-aes,-pclmulqdq,-sha-ni", "portable crypto", expected="features 0")
    probe(iso, "pentium", "no hardware source", expected="none")
    probe(iso, "pentium", "short VirtIO completions",
          ["-device", rng + ",max-bytes=16,period=4"])
    probe(iso, "pentium", "reject a stuck VirtIO source",
          ["-object", "rng-random,id=zero,filename=/dev/zero", "-device", rng + ",rng=zero"],
          expected="stuck")
