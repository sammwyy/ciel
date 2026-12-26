"""Compare the same Live system with and without a 16 MiB optional resource."""
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

from qemu_test import Ciel


def measure(iso, large):
    vm = Ciel(str(iso), mem=8, verbose=False)
    try:
        vm.start()
        assert vm.wait_for_serial("[mem ] desktop:"), vm.serial()
        time.sleep(0.4)
        vm.key("ctrl", "alt", "t")
        assert vm.wait_for_serial("opened window"), vm.serial()
        start = time.monotonic()
        vm.line("run /tests/livebytes.elf" + (" verify" if large else ""))
        assert vm.wait_for_serial("exit livebytes.elf:", timeout=120), vm.serial()
        elapsed = time.monotonic() - start
        log = vm.serial()
        assert "ring 3 exit status 0" in log and "[page] livebytes.elf" in log, log
        before = int(re.search(r"(\d+) KiB free before graphics", log)[1])
        idle = int(re.search(r"desktop: (\d+) KiB free", log)[1])
        exit_stats = re.search(r"exit livebytes.elf: .*", log)[0]
        print(f"{iso.name}: {iso.stat().st_size} B, pre-GUI {before} KiB, "
              f"desktop {idle} KiB, {exit_stats}, {elapsed:.2f}s")
        return before, idle
    finally:
        vm.stop()
        vm.cleanup()


def main():
    build = Path(sys.argv[1] if len(sys.argv) > 1 else "build")
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        members = tmp / "test.list"
        tree = tmp / "rootfs"
        names = (build / "test.list").read_text()
        for name in names.splitlines():
            (tree / name).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(build / "rootfs" / name, tree / name)
        with (tree / "system/optional.bin").open("wb") as stream:
            pattern = bytes(range(256)) * 5
            for i in range(16384):
                stream.write(pattern[i % 256:i % 256 + 1024])
        results = []
        for large in (False, True):
            members.write_text(names + ("system/optional.bin\n" if large else ""))
            iso = tmp / ("large.iso" if large else "base.iso")
            subprocess.run(["python3", "boot/bios/build_image.py", build / "ciel-test.elf",
                            members, "boot/bios/loader.asm", tmp / "boot.img", "--iso", iso],
                           check=True)
            results.append(measure(iso, large))
        assert all(abs(a - b) <= 64 for a, b in zip(*results)), results


if __name__ == "__main__":
    main()
