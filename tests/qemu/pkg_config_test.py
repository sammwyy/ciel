"""Repository precedence, admin checks and persistence on a disposable profile."""
from pathlib import Path
import subprocess
import sys
import tempfile

from qemu_test import Ciel

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from create_data import create


def session(iso, disk, name, checks):
    vm = Ciel(str(iso), mem=8, verbose=False)
    try:
        vm.start([disk])
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("[login] user prompt", 15), vm.serial()[-600:]
        vm.line(name)
        vm.line("")
        assert vm.wait_for_serial("text console ready", 60), vm.serial()[-600:]
        for args, status, message in checks:
            start = len(vm.serial())
            vm.line("pkg repo" + args)
            assert vm.wait_for_serial(f"ring 3 exit status {status}\n", 8, start), vm.serial()[start:]
            assert message in vm.serial()[start:], vm.serial()[start:]
        vm.line("shutdown")
        assert vm.proc.wait(timeout=15) == 0
    finally:
        vm.stop()
        vm.cleanup()


def run(build):
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        disk, iso = root / "profile.img", root / "pkg.iso"
        identity = create(disk, users=["alice:admins", "bob"], ask=lambda name: "")
        subprocess.run(["python3", "boot/bios/build_image.py", build / "ciel.elf",
                        build / "live.list", "boot/bios/loader.asm", root / "boot.img",
                        "--installed", "--data-uuid", str(identity), "--iso", iso], check=True)
        system, key = (build / "rootfs/system/registry/pkg.conf").read_text().split()
        shared = "http://10.0.2.2:8765"
        personal = "http://10.0.2.2:9876/test"
        session(iso, disk, "alice", [
            ("", 0, system + " (system)"),
            (" --global " + shared, 0, ""),
            (f" --global add tools {shared}/tools {key} Tools", 0, ""),
            ("", 0, shared + " (global)"),
        ])
        session(iso, disk, "bob", [
            ("", 0, shared + " (global)"),
            (" --global " + personal, 1, "Only admins"),
            (" --global reset", 1, "Only admins"),
            (" --global remove tools", 1, "Only admins"),
            (" remove tools", 0, ""),
            (f" add mine {personal} {key} Personal", 0, ""),
            (" " + personal + "/", 0, ""),
            (" http://bad:65536", 1, "Expected HTTP"),
            (" --global", 0, shared + " (global)"),
        ])
        session(iso, disk, "bob", [
            ("", 0, personal + " (personal)"),
            (" list", 0, "tools disabled (personal)"),
            (" list", 0, "mine Personal " + personal + " (personal)"),
            (" reset tools", 0, ""),
            ("", 0, "tools Tools " + shared + "/tools (global)"),
            (" remove mine", 0, ""),
            (" remove mine", 1, "Unknown repository"),
            (" reset", 0, ""),
            ("", 0, shared + " (global)"),
        ])
        session(iso, disk, "alice", [
            ("", 0, "tools Tools " + shared + "/tools (global)"),
            (" --global remove tools", 0, ""),
            (" --global reset", 0, ""),
            ("", 0, system + " (system)"),
        ])
        subprocess.run(["e2fsck", "-fn", disk], check=True)
    print("Repository overrides, admin checks and EXT2 reboot persistence (8 MiB): OK")


if __name__ == "__main__":
    run(Path(sys.argv[1] if len(sys.argv) > 1 else "build"))
