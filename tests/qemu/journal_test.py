"""Boot profiles cut on either side of the JBD commit barrier."""
from pathlib import Path
import subprocess
import sys
import tempfile

from accounts_test import create, image
from qemu_test import Ciel


def check(build, barrier):
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        disk = work / "profile.img"
        identity = create(disk, journal=True, users=["alice"], ask=lambda _: "")
        iso = image(work, build, identity, "normal")
        cut = subprocess.run([build / "tests/disk", disk, "512", f"cut-{barrier}"])
        assert cut.returncode == 42
        vm = Ciel(str(iso), mem=8, verbose=False)
        try:
            vm.start([disk], extra=("-cpu", "pentium,-apic"))
            vm.select_boot_mode("text")
            assert vm.wait_for_serial("[login] user prompt", 15), vm.serial()[-800:]
            vm.line("alice")
            vm.key("ret")
            assert vm.wait_for_serial("text console ready", 30), vm.serial()[-800:]
            assert "persistent profile active" in vm.serial()
            vm.line("echo recovered > ~/documents/check")
            vm.line("shutdown")
            assert vm.proc.wait(timeout=15) == 0
        finally:
            vm.stop()
            vm.cleanup()
        subprocess.run(["e2fsck", "-fn", disk], check=True)
        def inspect(command):
            return subprocess.check_output(["debugfs", "-R", command, disk])
        assert (b"committed" in inspect("ls /")) == (barrier >= 4)
        assert inspect("cat /users/alice/documents/check").strip() == b"recovered"


if __name__ == "__main__":
    for cut in (3, 4):
        check(Path(sys.argv[1]), cut)
    print("8 MiB: installed profile discards incomplete and replays committed transactions: OK")
