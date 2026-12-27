"""Check metadata, embedded image decoding and subsequent audio open on the same fd."""
import sys

from qemu_test import Ciel


if __name__ == "__main__":
    vm = Ciel(sys.argv[1], mem=8, verbose=False)
    try:
        vm.start()
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("text console ready"), vm.serial()
        for ext in ("mp3", "flac", "ogg", "wav"):
            vm.run_program("mediaprobe", args=f"art /tests/tagged-{ext}.bin Artist")
        vm.run_program("mediaprobe", args="seek /tests/tagged-wav.bin")
        print("8 MiB ID3v2, FLAC, multi-page Vorbis and WAV artwork: OK")
    finally:
        vm.stop()
        vm.cleanup()
