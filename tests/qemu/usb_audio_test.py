"""Synchronous UAC1 speaker on UHCI, including removal during a PCM wait."""
from pathlib import Path
import sys
import wave

from qemu_test import Ciel


def check(iso):
    vm = Ciel(iso, mem=8, verbose=False)
    capture = Path(vm.tmp) / "pcm.wav"
    try:
        vm.launch(["qemu-system-i386", "-cdrom", iso, "-m", "8", "-display", "none",
                   "-nic", "none", "-serial", "file:" + vm.serial_path, "-no-reboot",
                   "-qmp", f"tcp:127.0.0.1:{vm.qmp_port},server,nowait",
                   "-audiodev", f"wav,id=pcm,path={capture},out.frequency=48000",
                   "-device", "piix3-usb-uhci,id=host",
                   "-device", "usb-audio,id=first,bus=host.0,port=1,audiodev=pcm",
                   "-device", "usb-kbd,bus=host.0,port=2"])
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("text console ready")
        ready = "48000 Hz stereo on uhci"
        assert vm.wait_for_serial(ready, 5)
        start = len(vm.serial())
        vm.line("run /tests/pcm_demo.elf")
        assert vm.wait_for_serial("waiting for PCM queue", 5, start)
        vm.cmd("device_del", id="first")
        assert vm.wait_for_serial("audio device removed", 4, start)
        assert vm.wait_for_serial("ring 3 exit status 2", 4, start)
        vm.cmd("device_add", driver="usb-audio", id="second", bus="host.0",
               port="1", audiodev="pcm")
        assert vm.wait_for_serial(ready, 5, start)
        vm.run_program("pcm_demo")
        assert vm.serial().count("loaded audio/usb-audio.ko") == 1
        vm.stop()
        with wave.open(str(capture), "rb") as wav:
            assert wav.getnchannels() == 2 and wav.getsampwidth() == 2
            samples = memoryview(wav.readframes(wav.getnframes())).cast("h")
            assert sum(abs(v) > 500 for v in samples) > 32000
        print("UHCI UAC1: removal wakes PCM waiter, rebind, stereo WAV and drain: OK")
    except Exception:
        print(vm.serial()[-3200:])
        raise
    finally:
        if vm.proc and vm.proc.poll() is None:
            vm.stop()
        vm.cleanup()


if __name__ == "__main__":
    check(sys.argv[1])
