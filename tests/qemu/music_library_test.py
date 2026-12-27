"""Round-trip Music Player state on a disposable EXT2 profile."""
from contextlib import contextmanager
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import time
import wave

from qemu_test import Ciel


@contextmanager
def boot(iso, disk):
    vm = Ciel(str(iso), mem=8, verbose=False)
    try:
        vm.start(virtio=disk)
        assert vm.wait_for_serial("desktop starting"), vm.serial()
        assert "persistent profile active" in vm.serial()
        vm.key("ctrl", "alt", "t")
        assert vm.wait_for_serial("[page] shell.elf")
        yield vm
    finally:
        vm.stop()
        vm.cleanup()


def close_player(vm):
    start = len(vm.serial())
    vm.key("alt", "f4")
    assert vm.wait_for_serial("ring 3 exit status 0\n", 30, start), vm.serial()[start:]


def state(disk, name):
    return subprocess.check_output(["debugfs", "-R",
                                    f"cat /users/sammy/.data/apps/org.ciel.media_player/{name}", disk])


def library(work, disk, iso):
    # The last record is distinguishable by its PCM rate. Don't put the
    # folder under Music: without a saved index it would never be scanned.
    wav = work / "short.wav"
    with wave.open(str(wav), "wb") as out:
        out.setparams((1, 2, 22050, 0, "NONE", ""))
        out.writeframes(b"\x00\x01" * 1000)
    commands = ["mkdir /users/sammy/records"]
    commands += [f"write {wav} /users/sammy/records/t{i:04}.wav" for i in range(1087)]
    commands.append(f"write {work / 'long.wav'} /users/sammy/records/t1087.wav")
    subprocess.run(["debugfs", "-w", "-f", "-", disk], input="\n".join(commands) + "\n",
                   text=True, stdout=subprocess.DEVNULL, check=True)
    with boot(iso, disk) as vm:
        vm.start_jobs("play records", "opened stereo PCM at 22050 Hz")
        vm.key("spc")
        vm.key("ctrl", "s")  # queue the save while discovery is running
        close_player(vm)
        vm.line("shutdown")
        assert vm.proc.wait(timeout=10) == 0
    data = state(disk, "library.idx")
    magic, stride, folders, tracks = struct.unpack_from("<8sIII", data)
    assert magic == b"CielLib\0" and folders == 1 and tracks == 1088, (folders, tracks)
    assert data[20:532].split(b"\0")[0] == b"/users/sammy/records"
    assert len(data) == 532 + stride * tracks > 256 * 1024
    names = [data[i:i+64].split(b"\0")[0] for i in range(532, len(data), stride)]
    assert sorted(names) == [f"t{i:04}.wav".encode() for i in range(1088)]
    with boot(iso, disk) as vm:
        vm.start_jobs("play", "opened stereo PCM at 22050 Hz")
        time.sleep(6)
        start = len(vm.serial())
        vm.key("end")
        vm.key("ret")
        assert vm.wait_for_serial("opened stereo PCM at 16000 Hz", 5, start), vm.serial()[start:]
        vm.key("spc")
        vm.key("home")
        vm.key("delete")
        vm.key("ctrl", "s")
        close_player(vm)
        vm.line("shutdown")
        assert vm.proc.wait(timeout=10) == 0
    updated = state(disk, "library.idx")
    assert len(updated) == len(data) - stride and b"t0000.wav" not in updated
    assert b"t1087.wav" in state(disk, "playback")
    subprocess.run(["e2fsck", "-fn", disk], check=True)
    print("8 MiB: save, reboot, play track 1088 and remove a row from the disk index: OK")


def run(work, build):
    disk, iso = work / "music.img", work / "music.iso"
    identity = subprocess.check_output(["python3", "tools/create_data.py", disk, "--live"],
                                       text=True).strip()
    subprocess.run(["python3", "boot/bios/build_image.py", build / "ciel-test.elf",
                    build / "test.list", "boot/bios/loader.asm", work / "boot.img",
                    "--data-uuid", identity, "--iso", iso], check=True)
    wav = work / "long.wav"
    with wave.open(str(wav), "wb") as out:
        out.setparams((1, 2, 16000, 0, "NONE", ""))
        out.writeframes(b"\x00\x01\x00\xff" * 160000)
    subprocess.run(["debugfs", "-w", "-R", f"write {wav} /users/sammy/long.wav", disk], check=True)
    previous = None
    for launch in ("play long.wav", "play"):
        with boot(iso, disk) as vm:
            vm.start_jobs(launch, "opened stereo PCM at 16000 Hz")
            if not previous:
                vm.key("spc")
                vm.key("right")
            time.sleep(.7)
            close_player(vm)
            vm.line("shutdown")
            assert vm.proc.wait(timeout=10) == 0
        data = state(disk, "playback")
        magic, rate, total, frame, paused, path = struct.unpack("<8s4I512s", data)
        assert magic == b"CielPos1" and rate == 16000 and total == 320000 and paused == 1
        assert path.split(b"\0")[0] == b"/users/sammy/long.wav" and 80000 <= frame < 160000
        assert previous is None or frame == previous, (frame, previous)
        previous = frame
    print("8 MiB: track, paused state and exact PCM frame restored after reboot: OK")
    library(work, disk, iso)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        run(Path(tmp), Path(sys.argv[1]))
