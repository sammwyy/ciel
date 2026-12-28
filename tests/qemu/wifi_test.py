"""Run the real station, worker, DHCP and terminal with a test-only radio."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from qemu_test import Ciel


def run(iso):
    vm = Ciel(str(iso), mem=8, verbose=False)
    try:
        vm.start(extra=["-nic", "user,model=e1000,restrict=on"])
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("text console ready"), vm.serial()

        def command(line, status=0, password=None):
            start = len(vm.serial())
            vm.line(line)
            if password:
                assert vm.wait_for_serial("Passphrase:", 5, start), vm.serial()[start:]
                vm.line(password)
            assert vm.wait_for_serial(f"ring 3 exit status {status}\n", 12, start), vm.serial()[start:]
            return vm.serial()[start:]

        log = command("wifi connect lab", 1, "testpassword")
        assert "testpassword" not in log and "security mismatch" in log, log
        command("wifi open lab")
        assert "ip 192.0.2.25" in command("ifconfig wlan0")
        command("wifi disconnect")
        command("ifconfig wlan0", 1)
        assert "PANIC" not in vm.serial()
    finally:
        vm.stop()
        vm.cleanup()


def main(build):
    radio = build / "tests/wifi-radio.ko"
    if not radio.exists():
        return
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        tree = work / "rootfs"
        members = build / "live.list"
        for name in members.read_text().splitlines():
            (tree / name).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(build / "rootfs" / name, tree / name)
        module = tree / "system/drivers/network/rtl8821ce.ko"
        shutil.copyfile(radio, module)
        subprocess.run(["python3", "tools/drivers.py", tree / "system/registry/drivers.idx",
                        f"8086:100e={module}"], check=True)
        iso = work / "wireless.iso"
        subprocess.run(["python3", "boot/bios/build_image.py", build / "ciel.elf", members,
                        "boot/bios/loader.asm", work / "boot.img", "--tree", tree,
                        "--iso", iso], check=True)
        run(iso)
        print("8 MiB simulated Wi-Fi: password prompt, no downgrade, association, DHCP and disconnect: OK")


if __name__ == "__main__":
    main(Path(sys.argv[1]))
