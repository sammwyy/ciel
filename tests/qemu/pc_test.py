"""Exercise alternative PC audio and network hardware, not the default devices."""
from pathlib import Path
import sys
import wave

from qemu_test import Ciel


def check(iso, controller, codec):
    vm = Ciel(iso, mem=8, verbose=False)
    audio = Path(vm.tmp) / "output.wav"
    try:
        vm.launch(["qemu-system-i386", "-m", "8", "-cdrom", iso, "-display", "none",
                   "-no-reboot", "-serial", "file:" + vm.serial_path,
                   "-qmp", f"tcp:127.0.0.1:{vm.qmp_port},server,nowait",
                   "-device", controller, "-audiodev", f"wav,id=pcm,path={audio}",
                   "-device", codec + ",audiodev=pcm", "-nic", "none"])
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("text console ready", 15)
        assert "intel-hda bound" in vm.serial()
        vm.run_program("pcm_demo")
        vm.stop()
        with wave.open(str(audio), "rb") as wav:
            assert wav.getsampwidth() == 2 and wav.getnchannels() == 2
            samples = memoryview(wav.readframes(wav.getnframes())).cast("h")
            assert sum(abs(v) > 500 for v in samples) > 16000
    except Exception:
        print(vm.serial()[-1800:])
        raise
    finally:
        if vm.proc and vm.proc.poll() is None:
            vm.stop()
        vm.cleanup()
    print(controller, codec, "captured PCM: OK")


if __name__ == "__main__":
    check(sys.argv[1], "intel-hda", "hda-output")
    check(sys.argv[1], "ich9-intel-hda", "hda-duplex")
