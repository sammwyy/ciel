"""Root identity, independent system volume, and integrity-bound PCI modules."""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

from qemu_test import Ciel


def boot(iso, extra=(), recovery=False, dhcp=False):
    vm = Ciel(str(iso), mem=8, verbose=False)
    try:
        vm.start(extra=extra)
        assert vm.wait_for_serial("text console ready" if recovery else "desktop starting"), vm.serial()
        if dhcp:
            # A delayed link must still acquire a lease after desktop startup.
            assert vm.wait_for_serial("(DHCP)", 7), vm.serial()
        log = vm.serial()
        assert ("[root]" in log) != recovery, log
        return log
    finally:
        vm.stop()
        vm.cleanup()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("build", type=Path)
    build = parser.parse_args().build
    iso = build / "ciel.iso"
    members = build / "live.list"
    module = "system/drivers/network/e1000.ko"
    if module not in members.read_text().splitlines():
        return
    second = ("-drive", f"file={iso},media=cdrom,index=3,readonly=on", "-boot", "d")
    log = boot(iso, ("-nic", "none"))
    assert "[mod ] loaded audio/ac97-intel.ko" in log and "network/" not in log, log
    assert "Ambiguous system root" in boot(iso, second, recovery=True)
    with tempfile.TemporaryDirectory() as temp:
        tree = Path(temp) / "rootfs"
        for name in members.read_text().splitlines():
            (tree / name).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(build / "rootfs" / name, tree / name)
        bad = Path(temp) / "variant.iso"
        command = ["python3", "boot/bios/build_image.py", build / "ciel.elf",
                   members, "boot/bios/loader.asm", Path(temp) / "boot.img",
                   "--tree", tree, "--iso", bad]
        # Exercise the wireless ELF relocations without PCI passthrough.
        # A mismatched index must never make the probe claim an Intel NIC.
        wifi = tree / "system/drivers/network/rtl8821ce.ko"
        index = tree / "system/registry/drivers.idx"
        original = index.read_bytes()

        # The NIC and its alias both come after the old fixed limits.
        aliases = [f"1234:{i:04x}" for i in range(256)] + ["8086:100e"]
        subprocess.run(["python3", "tools/drivers.py", index,
                        f"{','.join(aliases)}={tree / module}"], check=True)
        subprocess.run(command, check=True)
        extra = []
        for bus in range(3):
            extra += ["-device", f"pci-bridge,id=b{bus},chassis_nr={bus+1}"]
            extra += ["-device", f"pci-testdev,bus=b{bus}"] * 22
        extra += ["-netdev", "user,id=late,restrict=on", "-device", "e1000,bus=b2,netdev=late"]
        log = boot(bad, extra, dhcp=True)
        assert "registry full" not in log and log.count("registered e1000") == 1, log
        assert "e1000 bound to pci:03:" in log, log

        # Even a digest-matched index must be structurally valid. A short
        # hardware table must prevent any module from initializing.
        index.write_bytes(index.read_bytes()[:-1])
        subprocess.run(command, check=True)
        log = boot(bad)
        assert "[mod ] rejected driver index" in log and "registered e1000" not in log, log

        subprocess.run(["python3", "tools/drivers.py", index, f"8086:100e={wifi}"], check=True)
        subprocess.run(command, check=True)
        log = boot(bad)
        assert "registered rtl8821ce" in log and "[mod ] rejected network/rtl8821ce.ko" in log, log
        assert "rtl8821ce bound" not in log and "(DHCP)" not in log, log
        index.write_bytes(original)
        (tree / module).write_bytes(b"bad module")
        subprocess.run(command, check=True)
        log = boot(bad, second)
        assert "[mod ] rejected network/e1000.ko" in log and "(DHCP)" not in log, log
        # A broken object with a matching digest must still pass ELF validation.
        subprocess.run(["python3", "tools/drivers.py", tree / "system/registry/drivers.idx",
                        f"8086:100e={tree / module}"], check=True)
        subprocess.run(command, check=True)
        log = boot(bad)
        assert "[mod ] invalid ELF header" in log and "(DHCP)" not in log, log
        subprocess.run(command + ["--root", "1" * 32], check=True)
        assert "System root unavailable" in boot(bad, second, recovery=True)
    # A fallback earlier in PCI order must not preempt the primary module.
    log = boot(iso, ("-device", "rtl8139", "-netdev", "user,id=primary",
                     "-device", "e1000,netdev=primary"), dhcp=True)
    assert "realtek bound" not in log, log
    assert "[mod ] loaded network/e1000.ko" in log and "(DHCP)" in log, log
    log = boot(iso, ("-nic", "user,model=e1000-82545em,restrict=on"), dhcp=True)
    assert "8086:100f" in log and "(DHCP)" in log, log
    print("Live root identity, recovery and PCI module integrity: OK")


if __name__ == "__main__":
    main()
