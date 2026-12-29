"""Exercise alternative PC audio and network hardware, not the default devices."""
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import wave

from qemu_test import Ciel


def check(iso, controller, codec, nic="rtl8139", pnp=False):
    vm = Ciel(iso, mem=8, verbose=False)
    audio = Path(vm.tmp) / "output.wav"
    try:
        vm.launch(["qemu-system-i386", "-m", "8", "-cdrom", iso, "-display", "none",
                   "-no-reboot", "-serial", "file:" + vm.serial_path,
                   "-qmp", f"tcp:127.0.0.1:{vm.qmp_port},server,nowait",
                   *(["-device", controller] if controller else ["-vga", "vmware"]),
                   "-audiodev", f"wav,id=pcm,path={audio}",
                   "-device", codec + ",audiodev=pcm", "-netdev", "user,id=lan,restrict=on",
                   "-device", f"{nic},netdev=lan,id=nic"])
        if nic == "pcnet":
            vm.cmd("set_link", name="nic", up=False)
        vm.select_boot_mode("text")
        if nic == "pcnet":
            assert vm.wait_for_serial("pcnet bound", 10)
            time.sleep(.3)  # First DHCP discover went out before the link came up.
            vm.cmd("set_link", name="nic", up=True)
        assert vm.wait_for_serial("text console ready", 15)
        driver = "intel-hda" if controller else {
            "AC97": "ac97-audio", "ES1370": "audiopci", "sb16": "sb16"
        }[codec]
        assert driver + " bound" in vm.serial()
        if pnp:
            assert " sb16=" not in vm.serial() and "16-bit DMA" in vm.serial()
        assert ("PCnet" if nic == "pcnet" else "RTL8139") in vm.serial()
        assert vm.wait_for_serial("(DHCP)", 5), vm.serial()
        vm.line("ifconfig")
        assert vm.wait_for_serial("ip 10.0.2.15", 5)
        if nic == "pcnet":
            # Cross both ring boundaries with ARP and gateway replies.
            for _ in range(9):
                start = len(vm.serial())
                vm.line("ping 10.0.2.2")
                assert vm.wait_for_serial("reply from 10.0.2.2", 4, start)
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
    print(codec + (" PnP BIOS" if pnp else ""), "captured PCM and", nic, "DHCP: OK")


def pnp_audio(build, tmp):
    rom, loader, iso = tmp / "pnp.bin", tmp / "loader.asm", tmp / "pnp.iso"
    subprocess.run(["nasm", "-f", "bin", "tests/qemu/pnp.asm", "-o", rom], check=True)
    loader.write_text(f'%define PNP_FIXTURE "{rom}"\n%include "boot/bios/loader.asm"\n')
    subprocess.run(["python3", "boot/bios/build_image.py", build / "ciel-test.elf",
                    build / "test.list", loader, tmp / "pnp.img", "--iso", iso], check=True)
    check(str(iso), None, "sb16", pnp=True)


if __name__ == "__main__":
    check(sys.argv[1], None, "AC97")
    check(sys.argv[1], "intel-hda", "hda-output")
    check(sys.argv[1], "ich9-intel-hda", "hda-duplex")
    check(sys.argv[1], None, "ES1370", "pcnet")
    build = Path(sys.argv[1]).parent
    if "system/drivers/audio/sb16.ko" in (build / "test.list").read_text().splitlines():
        with tempfile.TemporaryDirectory() as tmp:
            iso = Path(tmp) / "isa.iso"
            for width in ("8", "16"):
                subprocess.run(["python3", "boot/bios/build_image.py", build / "ciel-test.elf",
                                build / "test.list", "boot/bios/loader.asm", Path(tmp) / "isa.img",
                                "--iso", iso, "--sb16", width], check=True)
                check(str(iso), None, "sb16")
            pnp_audio(build, Path(tmp))
