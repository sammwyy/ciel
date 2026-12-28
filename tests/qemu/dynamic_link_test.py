#!/usr/bin/env python3
"""Exercise the ring-3 loader, shared code and private process state."""

import argparse

from qemu_test import Ciel


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--iso", default="build/ciel-test.iso")
    parser.add_argument("--mem", type=int, default=8)
    args = parser.parse_args()
    vm = Ciel(args.iso, mem=args.mem, verbose=False)
    try:
        vm.start()
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("[tty] text console ready"), vm.serial()

        # A second process must reuse code with fresh mutable state.
        log = vm.run_program("chainprobe")
        assert "[page] chainprobe.elf first text page from medium" in log, log
        log = vm.run_program("chainprobe")
        assert "reused libcielstate.so read-only pages" in log, log
        for probe in ("chainopen", "chainclose", "tlsprobe", "gdprobe",
                      "gd_consumer_probe", "versionprobe", "versionopen",
                      "largeprobe", "libprobe", "manylibs", "mathprobe", "staticmath"):
            vm.run_program(probe)

        for probe in ("lifecycle", "staticlife"):
            for arg, status in (("", 23), ("exit", 24), ("_Exit", 25)):
                log = vm.run_program(probe, args=arg, status=status)
                assert log.count("finalized\n") == (arg != "_Exit"), log

        vm.run_program("libtamper", status=142)
        log = vm.run_program("formats")
        assert not any(f"lib{codec}.so" in log for codec in
                       ("cielbmp", "wav", "cielstb", "cielwebp", "vorbis", "mp3", "flac")), log
        log = vm.run_program("mediaprobe")
        assert log.count("libcielbmp.so.1 read-only pages") == 1, log
        assert "libwav.so.1" not in log, log
        audio = dict(wav="/apps/media_player.app/assets/demo.wav", mp3="/tests/tone.mp3",
                     vorbis="/tests/tone.ogg", flac="/tests/tone.flac")
        for codec, path in audio.items():
            other = audio["mp3" if codec == "wav" else "wav"]
            log = vm.run_program(f"direct_{codec}", args=f"{path} {other}")
            assert f"lib{codec}.so.1" in log and "libaudio.so.1" not in log, log
            assert all(f"lib{name}.so.1" not in log for name in audio if name != codec), log
        print("Direct SDK audio readers, file seeks and provider isolation: OK")
        vm.run_program("libprobe")
        vm.run_program("bundleprobe")
        pids = vm.start_jobs("alpha", "ring 3 exit status 27\n")
        assert len(pids) == 2, vm.serial()
        print(f"{args.mem} MiB shared objects, TLS and write protection: OK")
    finally:
        vm.stop()
        vm.cleanup()


if __name__ == "__main__":
    main()
