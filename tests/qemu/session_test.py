"""Exercise the same shell and verify guest data, not prompts or pixels."""
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

from qemu_test import Ciel


SCRIPT = """cd /tmp
rm -f result case empty status errors out env ordered which foreign
mkdir -p scratch/sub
echo 'hello world' > scratch/sub/a && echo hello\\ again >> scratch/sub/a
cp -r scratch clone && mv clone/sub/a result && rm -r clone scratch
echo dog > pets; echo CAT3 >> pets; grep -in '^[a-c]a+t[0-9]$' pets > case
cat < result | grep nobody > empty || echo $? > status
cat missing 2>errors || corebox echo yes >out
export SAMPLE=inherited; shell -c 'echo "$SAMPLE"' > env
alias show=echo; show 2 > numbers; show 1 >> numbers; sort numbers > ordered
which grep > which
help grep > usage
grep --help | head -n1 > synopsis
grep --ignore-case --line-number cat pets | tail --lines=1 > longflags
echo "${SAMPLE}_value" > braced # ignore this > bad
exit --help > safe
/tests/stream.elf | tail -n 1 > foreign
cat | missing-stage
/tests/sessionprobe.elf
"""


def verify(vm, line, status, timeout=30):
    start = len(vm.serial())
    vm.line(line)
    assert vm.wait_for_serial(f"ring 3 exit status {status}\n", timeout, start), vm.serial()[start:]


def session(vm):
    verify(vm, "source /tests/session", 60)
    verify(vm, "/tests/ipcprobe.elf", 67)
    verify(vm, "/tests/watchprobe.elf", 68)


def run(iso):
    vm = Ciel(str(iso), mem=8, verbose=False)
    try:
        vm.start()
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("text console ready")
        session(vm)
        vm.line("desktop")
        assert vm.wait_for_serial("desktop starting"), vm.serial()
        vm.key("ctrl", "alt", "t")
        assert vm.wait_for_serial("opened window")
        session(vm)
        verify(vm, "source /tests/large", 62, 120)
        vm.line("pwd > /tmp/first")
        first = vm.start_jobs("cat | cat", "spawned pid")
        assert len(first) == 2, vm.serial()
        vm.key("ctrl", "z")
        vm.run_program("hello", status=17)
        vm.line("bg")
        vm.line("fg")
        start = len(vm.serial())
        vm.key("ctrl", "alt", "t")
        assert vm.wait_for_serial("opened window", start=start)
        vm.line("cd /shared; pwd > /tmp/second")
        # An invalid final stage must release both held children. The next
        # pipeline crosses the old eight-process ceiling in the second PTY.
        failed = vm.start_jobs("cat | cat | missing-stage", "killed pid")
        assert len(failed) == 2 and all(f"killed pid {p}\n" in vm.serial() for p in failed)
        second = vm.start_jobs("cat | cat | cat", "spawned pid")
        assert len(second) == 3, vm.serial()
        vm.key("ctrl", "c")
        for pid in second:
            assert vm.wait_for_serial(f"killed pid {pid}\n", start=start)
        assert not any(f"killed pid {pid}\n" in vm.serial() for pid in first)
        verify(vm, "/tests/sessionprobe.elf second", 64)
        blocked = vm.start_jobs("cat | wc", "spawned pid")
        assert len(blocked) == 2
        vm.key("alt", "f4")
        assert vm.wait_for_serial("closed window", start=start)
        for pid in blocked:
            assert vm.wait_for_serial(f"killed pid {pid}\n", start=start), vm.serial()[start:]
        time.sleep(.3)
        vm.key("ctrl", "c")
        for pid in first:
            assert vm.wait_for_serial(f"killed pid {pid}\n", start=start), vm.serial()[start:]
        vm.run_program("hello", status=17)
        assert not re.search("KERNEL PANIC|user exception", vm.serial())
        print("8 MiB TTY/PTY, 10 MiB input, descriptor lifetime and isolated jobs: OK")
    finally:
        vm.stop()
        vm.cleanup()


def main(build):
    with tempfile.TemporaryDirectory() as work:
        work = Path(work)
        tree = work / "rootfs"
        names = (build / "test.list").read_text()
        for name in names.splitlines():
            (tree / name).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(build / "rootfs" / name, tree / name)
        (tree / "tests/session").write_text(SCRIPT)
        (tree / "tests/large").write_text(
            "cat /tests/log | grep error | head -n 3 >early\n"
            "cat /tests/log | grep error | wc -l >all\n"
            "/tests/sessionprobe.elf large\n")
        with (tree / "tests/log").open("wb") as f:
            for _ in range(2560):
                f.write(b"error\n" + (b"x" * 4089 + b"\n"))
        members = work / "test.list"
        members.write_text(names + "tests/session\ntests/large\ntests/log\n")
        iso = work / "session.iso"
        subprocess.run(["python3", "boot/bios/build_image.py", build / "ciel-test.elf",
                        members, "boot/bios/loader.asm", work / "boot.img", "--iso", iso], check=True)
        run(iso)


if __name__ == "__main__":
    main(Path(sys.argv[1]))
