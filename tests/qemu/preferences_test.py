"""Exercise RAMFS and disposable installed profiles through the same settings API."""
from contextlib import contextmanager
from pathlib import Path
import subprocess
import sys
import tempfile

from accounts_test import create, image
from qemu_test import Ciel


def login(vm, start=0, second=False):
    assert vm.wait_for_serial("password prompt (graphics)", 15, start), vm.serial()[-500:]
    if second:
        for key in ("down", "down", "ret"):
            vm.key(key)
    if "demo password prompt" in vm.serial()[start:]:
        vm.line("1234")
        vm.demo_entered = True
    else:
        vm.key("ret")
    assert vm.wait_for_serial("desktop starting", 60, start), vm.serial()[-500:]
    vm.key("ctrl", "alt", "t")
    assert vm.wait_for_serial("[page] shell.elf", 5, start)


@contextmanager
def boot(iso, disk=None):
    vm = Ciel(str(iso), mem=8, verbose=False)
    try:
        vm.start(virtio=disk)
        login(vm)
        if disk is None:
            vm.run_program("preferences", args="ram")
        yield vm
        vm.line("shutdown")
        assert vm.proc.wait(timeout=15) == 0
        assert "KERNEL PANIC" not in vm.serial() and "save failed" not in vm.serial()
    finally:
        vm.stop()
        vm.cleanup()


def relogin(vm, second=False):
    start = len(vm.serial())
    for key in ("f12", "end", "up", "ret", "left", "ret"):
        vm.key(key)
    login(vm, start, second)


def configure(vm):
    vm.run_program("preferences", args="defaults")
    for page in ("privacy", "taskbar"):
        vm.start_jobs("settings " + page, "'" + page.title() + "'")
        start = len(vm.serial())
        vm.key("2")
        if page == "taskbar":
            vm.key("9")
        vm.key("ret")
        assert vm.wait_for_serial("ring 3 exit status 0\n", 5, start), vm.serial()[start:]
    vm.start_jobs("settings power", "'Power'")
    vm.key("left")
    vm.key("c")
    vm.key("1")
    vm.key("2")
    vm.key("2")
    vm.key("ret")
    assert vm.wait_for_serial("[power] plan=0", 5), vm.serial()
    vm.start_jobs("settings appearance", "'Appearance'")
    vm.key("right")
    vm.key("right")
    vm.key("ctrl", "tab")
    vm.key("right")
    start = len(vm.serial())
    vm.key("ret")
    assert vm.wait_for_serial("ring 3 exit status 0\n", 5, start), vm.serial()[start:]
    vm.run_program("preferences", args="set")


def spanish(vm, action):
    # Slash is Shift+7 on the restored Spanish keyboard.
    start = len(vm.serial())
    vm.line("run &tests&preferences.elf " + action)
    assert vm.wait_for_serial("ring 3 exit status 0\n", 5, start), vm.serial()[start:]


def run(build):
    with boot(build / "ciel-test.iso") as vm:
        configure(vm)
        relogin(vm)
        spanish(vm, "saved")
        spanish(vm, "invalid")
        relogin(vm)
        vm.run_program("preferences", args="partial")
    with boot(build / "ciel-test.iso") as vm:
        vm.run_program("preferences", args="defaults")
    print("8 MiB: Live relogin, invalid values, display fallback and fresh boot: OK")

    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        disk = work / "prefs.img"
        identity = create(disk, users=["alice", "bob"], ask=lambda _: "")
        iso = image(work, build, identity, "fast")
        with boot(iso, disk) as vm:
            vm.run_program("preferences", args="disk")
            configure(vm)
        with boot(iso, disk) as vm:
            spanish(vm, "saved")
            relogin(vm, second=True)
            assert "authenticated uid=1001" in vm.serial()
            vm.run_program("preferences", args="defaults")
            vm.line("cp /apps/image_viewer.app/assets/demo.bmp ~/pictures/sample.bmp")
            vm.start_jobs("settings appearance", "'Appearance'")
            start = len(vm.serial())
            vm.key("ctrl", "o")
            assert vm.wait_for_serial("'Open file'", 5, start)
            vm.key("ret")
            assert vm.wait_for_serial("exit file_dialog.elf:", 5, start)
            vm.key("ctrl", "tab")
            vm.key("left")
            vm.key("ret")
            assert vm.wait_for_serial("exit main.elf:", 5, start), vm.serial()[start:]
            vm.run_program("preferences", args="picture")
            relogin(vm, second=True)
            vm.run_program("preferences", args="picture")
        subprocess.run(["e2fsck", "-fn", disk], check=True)
    print("8 MiB: EXT2 preference reboot and separate account defaults: OK")


if __name__ == "__main__":
    run(Path(sys.argv[1]))
