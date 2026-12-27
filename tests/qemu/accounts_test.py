"""Login, home isolation and boot profiles. Use only disposable images."""
from pathlib import Path
import secrets
import subprocess
import sys
import tempfile

from qemu_test import Ciel

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from create_data import create


def image(work, build, identity, mode):
    iso = work / f"{mode}.iso"
    subprocess.run(["python3", "boot/bios/build_image.py", build / "ciel-test.elf",
                    build / "test.list", "boot/bios/loader.asm", work / "boot.img",
                    "--installed", "--data-uuid", str(identity), "--iso", iso,
                    "--boot", mode, "--timeout", "0" if mode == "fast" else "3"], check=True)
    return iso


def check(iso, disk, name, password=None):
    vm = Ciel(str(iso), mem=8, verbose=False)
    try:
        vm.start([disk])
        if name != "bob":
            vm.select_boot_mode("text")
        if password:
            assert vm.wait_for_serial("[login] user prompt", 15), vm.serial()[-600:]
            assert "spawned pid" not in vm.serial()
            if name == "alice":
                vm.line(name)
                vm.line("not the password")
                assert vm.wait_for_serial("[login] denied", 60), vm.serial()[-400:]
                assert "spawned pid" not in vm.serial()
                assert vm.wait_for_serial("[login] user prompt", 5, vm.serial().index("denied"))
            vm.line(name)
            vm.line(password)
            assert vm.wait_for_serial("[login] authenticated", 60), vm.serial()[-400:]
            assert password not in vm.serial()
        if name == "bob":
            assert vm.wait_for_serial("desktop starting")
            vm.key("ctrl", "alt", "t")
            assert vm.wait_for_serial("opened window")
        else:
            assert vm.wait_for_serial("text console ready")
        vm.run_program("identity", args=f"{name} ~")
        vm.line("shutdown")
        assert vm.proc.wait(timeout=15) == 0
    finally:
        vm.stop()
        vm.cleanup()


def main(build):
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        disk = work / "accounts.img"
        passwords = {n: secrets.token_hex(10) for n in ("alice", "bob")}
        identity = create(disk, users=["alice:admins:Alice Admin", "bob"], ask=passwords.get)
        check(build / "ciel-test.iso", disk, "sammy")
        vm = Ciel(str(image(work, build, identity, "fast")), mem=8, verbose=False)
        try:
            vm.start()
            assert vm.wait_for_serial("refusing unauthenticated fallback"), vm.serial()[-500:]
            vm.line("retry")
            vm.line("shutdown")
            assert vm.proc.wait(timeout=10) == 0
            assert "spawned pid" not in vm.serial()
        finally:
            vm.stop()
            vm.cleanup()
        for name, mode in (("alice", "verbose"), ("bob", "fast")):
            check(image(work, build, identity, mode), disk, name, passwords[name])
            subprocess.run(["e2fsck", "-fn", disk], check=True)
    print("8 MiB: Live, installed login, groups, private homes and shared data: OK")


if __name__ == "__main__":
    main(Path(sys.argv[1]))
