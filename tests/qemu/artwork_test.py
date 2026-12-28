"""Check metadata, embedded image decoding and subsequent audio open on the same fd."""
import sys

from qemu_test import Ciel


if __name__ == "__main__":
    vm = Ciel(sys.argv[1], mem=8, verbose=False)
    try:
        vm.start()
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("text console ready"), vm.serial()
        vm.run_program("mediaprobe", args="publish")
        vm.run_program("mediaprobe", args="consume")
        print("8 MiB cross-process preview copy and same-size replacement invalidation: OK")
        vm.run_program("mediaprobe", args="scaled")
        log = vm.run_program("imgcodecs")
        assert "libimage.so.1" not in log, log
        print("8 MiB: 1024x512 RGBA scanlines, reduced JPEG and standalone libpng/libjpeg: OK")
        for ext in ("mp3", "flac", "ogg", "wav"):
            vm.run_program("mediaprobe", args=f"art /tests/tagged-{ext}.bin Artist")
        vm.run_program("mediaprobe", args="seek /tests/tagged-wav.bin")
        vm.run_program("mediaprobe", args="eq")
        print("8 MiB track/album gain, peak cap, stereo EQ, flat bypass and saturation: OK")
        vm.run_program("mediaprobe", args="playlists")
        print("8 MiB M3U8 and PLS relative paths, ordering and URL exclusion: OK")
        print("8 MiB ID3v2, FLAC, multi-page Vorbis and WAV artwork: OK")
    finally:
        vm.stop()
        vm.cleanup()
