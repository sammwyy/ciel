"""Exercise an isolated, disposable TPM. No host device or persistent state."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time

from qemu_test import Ciel


def test(iso, root, device, interface, policy):
    ctrl = root / "ctrl"
    with subprocess.Popen(["swtpm", "socket", "--tpm2", "--tpmstate", f"dir={root}",
                           "--ctrl", f"type=unixio,path={ctrl}", "--terminate"]) as tpm:
        vm = Ciel(iso, mem=8, verbose=False)
        try:
            for _ in range(100):
                if ctrl.exists():
                    break
                time.sleep(.02)
            rng = ["-device", "virtio-rng-pci,disable-modern=on"] if policy else []
            vm.start(extra=["-cpu", "pentium", *rng, "-chardev", f"socket,id=ctl,path={ctrl}",
                            "-tpmdev", "emulator,id=tpm,chardev=ctl",
                            "-device", f"{device},tpmdev=tpm"])
            vm.select_boot_mode("text")
            assert vm.wait_for_serial("text console ready"), vm.serial()
            assert f"TPM 2.0 {interface} available" in vm.serial(), vm.serial()
            vm.run_program("sharedcrypto", args="policy" if policy else "tpm")
            checks = "encrypted PCR sessions and authorization" if policy else "TPM-only entropy and sealing"
            print(f"8 MiB Pentium: TPM {interface} {checks}: OK")
        finally:
            if vm.proc and vm.proc.poll() is None:
                vm.stop()
            vm.cleanup()
            tpm.terminate()


if __name__ == "__main__":
    if shutil.which("swtpm"):
        for device, interface in (("tpm-tis", "FIFO"), ("tpm-crb", "CRB")):
            for policy in (False, True):
                with tempfile.TemporaryDirectory() as folder:
                    test(sys.argv[1], Path(folder), device, interface, policy)
    else:
        print("TPM 2.0: skipped (install swtpm)")
