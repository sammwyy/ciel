"""Check desktop link activation, per-user defaults, changes and persistence."""
from pathlib import Path
import subprocess
import sys
import tempfile
import time

from accounts_test import create, image
from preferences_test import boot, relogin


def exercise(vm):
    vm.run_program("desktoplinks", args="create")
    vm.start_jobs("open ~/desktop/Note", "'Text Editor'")
    vm.key("alt", "f4")
    vm.start_jobs("open ~/desktop/Folder", "'File Explorer'")
    vm.key("alt", "f4")
    time.sleep(.4)
    relogin(vm)
    vm.run_program("desktoplinks", args="saved")


def run(build):
    with boot(build / "ciel-test.iso") as vm:
        exercise(vm)
        vm.run_program("desktoplinks", args="clear")
        start = len(vm.serial())
        relogin(vm)
        assert ", 0 icons)" in vm.serial()[start:]
        vm.run_program("desktoplinks", args="empty")
    print("8 MiB: RAMFS links, activation and empty desktop after login: OK")
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        disk = work / "links.img"
        identity = create(disk, users=["alice", "bob"], ask=lambda _: "")
        iso = image(work, build, identity, "fast")
        with boot(iso, disk) as vm:
            exercise(vm)
        with boot(iso, disk) as vm:
            vm.run_program("desktoplinks", args="saved")
            relogin(vm, second=True)
            vm.run_program("desktoplinks", args="isolation")
        subprocess.run(["e2fsck", "-fn", disk], check=True)
    print("8 MiB: EXT2 links, deleted defaults, reboot and user isolation: OK")


if __name__ == "__main__":
    run(Path(sys.argv[1]))
