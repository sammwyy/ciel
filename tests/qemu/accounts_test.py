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


def check(iso, disk, name, password=None, switch_to=None):
    vm = Ciel(str(iso), mem=8, verbose=False)
    try:
        vm.start([disk])
        if name != "bob":
            vm.select_boot_mode("text")
        if name == "bob":
            assert vm.wait_for_serial("[login] password prompt (graphics)", 15), vm.serial()
            assert "spawned pid" not in vm.serial()
            # An empty submission must not bypass Alice's password.
            vm.key("ret")
            assert vm.wait_for_serial("[login] denied", 60), vm.serial()
            assert "desktop starting" not in vm.serial()
            assert vm.wait_for_serial("[login] retry ready", 5)
            for key in ("up", "down", "ret", "ret"):
                vm.key(key)
            assert vm.wait_for_serial("[login] authenticated uid=1001", 60), vm.serial()
        elif password:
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
        if name == "bob":
            vm.line("settings users")
            assert vm.wait_for_serial("'Users'"), vm.serial()
            vm.key("tab")
            vm.line("My new tip")
            assert vm.wait_for_serial("closed window 2", 5), vm.serial()
            vm.start_jobs("echo test > /tmp/old-session", "ring 3 exit status 0")
            vm.line("edit /system/docs/help.txt")
            assert vm.wait_for_serial("'Text Editor'", 5)
            start = len(vm.serial())
            for key in ("f12", "end", "up", "ret", "left", "ret"):
                vm.key(key)
            assert vm.wait_for_serial("[login] password prompt (graphics)", 8, start), vm.serial()
            log = vm.serial()[start:]
            assert "'Terminal'" in log and "'Text Editor'" in log and "session ended" in log
            vm.line(switch_to)
            assert vm.wait_for_serial("[login] authenticated uid=1000", 60, start), vm.serial()
            assert vm.wait_for_serial("desktop starting", 5, start)
            assert switch_to not in vm.serial() and vm.serial().count("[boot] Ciel ") == 1
            vm.key("ctrl", "alt", "t")
            assert vm.wait_for_serial("[page] shell.elf", 5, start)
            vm.run_program("identity", args="alice ~ return")
        vm.line("shutdown")
        assert vm.proc.wait(timeout=15) == 0
        if name == "bob":
            hint = subprocess.check_output(["debugfs", "-R", "cat /users/bob/.config/login.tip",
                                            disk], stderr=subprocess.DEVNULL)
            assert hint == b"My new tip", hint
    finally:
        vm.stop()
        vm.cleanup()


def demo(iso):
    vm = Ciel(str(iso), mem=8, verbose=False)
    try:
        vm.start()
        assert vm.wait_for_serial("[login] demo password prompt (graphics)", 15), vm.serial()
        vm.key("ctrl", "alt", "t")
        vm.key("ret")
        assert vm.wait_for_serial("[login] denied", 5), vm.serial()
        assert not any(marker in vm.serial() for marker in ("desktop starting", "spawned pid"))
        assert vm.wait_for_serial("[login] retry ready", 5)
        for key in ("tab", "tab", "tab", "ret", "down", "ret"):
            vm.key(key)
        vm.line("1234")
        assert vm.wait_for_serial("[login] authenticated uid=1000", 5), vm.serial()
        assert vm.wait_for_serial("desktop starting", 5)
    finally:
        vm.stop()
        vm.cleanup()


def main(build):
    demo(build / "ciel.iso")
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        disk = work / "accounts.img"
        passwords = {"alice": secrets.token_hex(10), "bob": ""}
        identity = create(disk, users=["alice:admins:Alice Admin", "bob"], ask=passwords.get,
                          tips=["alice:Our first campsite"])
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
            check(image(work, build, identity, mode), disk, name, passwords[name], passwords["alice"])
            subprocess.run(["e2fsck", "-fn", disk], check=True)
    print("8 MiB: Live, installed login, groups, private homes and shared data: OK")


if __name__ == "__main__":
    main(Path(sys.argv[1]))
