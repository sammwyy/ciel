"""Serial measurements on the production ISO. No writable storage."""
import argparse
from pathlib import Path
import subprocess

from battery_test import panel_table, table
from qemu_test import Ciel


def measure(iso, memory, cpu="pentium", *, nic=None, audio=None, usb=None, vga="std",
            cpus=1, aml=False, apm=False, modules=()):
    vm = Ciel(iso, mem=memory, verbose=False)
    try:
        args = ["qemu-system-i386", "-cdrom", str(iso), "-m", str(memory), "-cpu", cpu,
                "-smp", str(cpus), "-accel", "tcg", "-display", "none",
                "-serial", "file:" + vm.serial_path,
                "-qmp", f"tcp:127.0.0.1:{vm.qmp_port},server,nowait", "-no-reboot"]
        if vga in ("rv100", "rage128p"):
            args += ["-vga", "none", "-device", "ati-vga,model=" + vga]
        else:
            args += ["-vga", vga]
        if usb:
            args += ["-device", usb + ",id=host"]
        if nic == "usb-net":
            args += ["-netdev", "user,id=lan,restrict=on", "-device",
                     "usb-net,bus=host.0,port=1,netdev=lan"]
        else:
            args += ["-nic", f"user,model={nic},restrict=on" if nic else "none"]
        if audio:
            args += ["-audiodev", "none,id=pcm"]
            if audio.endswith("-hda"):
                args += ["-device", audio, "-device", "hda-output,audiodev=pcm"]
            elif audio == "usb-audio":
                args += ["-device", "usb-audio,bus=host.0,port=1,audiodev=pcm"]
            else:
                args += ["-device", audio + ",audiodev=pcm"]
        if apm:
            args += ["-machine", "acpi=off"]
        if aml:
            path = Path(vm.tmp) / "laptop.aml"
            path.write_bytes(table(750, True) + panel_table())
            args += ["-acpitable", f"sig=SSDT,rev=2,data={path}"]
        power = "apm" if apm else "laptop-ssdt" if aml else "acpi"
        print(memory, "MiB", cpu, cpus, "CPU(s)", vga, nic or "-", audio or "-", usb or "-",
              power, flush=True)
        vm.launch(args)
        vm.select_boot_mode("text" if memory == 4 else "vbe800")
        assert vm.wait_for_serial("text console ready" if memory == 4 else "[mem ] desktop:"), vm.serial()
        if nic:
            assert vm.wait_for_serial("(DHCP)", 8), vm.serial()
        if audio == "usb-audio":
            assert vm.wait_for_serial("48000 Hz stereo on uhci", 5), vm.serial()
        if vga in ("rv100", "rage128p"):
            assert "verified VBE fill and copy" in vm.serial(), vm.serial()
        log = vm.serial()
        assert f"CPUs online: {cpus}" in log, log
        if usb:
            assert f"{usb.split('-')[-1]} bound" in log, log
        loaded = {Path(line.split()[-1]).stem for line in log.splitlines()
                  if line.startswith("[mod ] loaded ")}
        assert loaded == set(modules) and "[mod ] rejected" not in log, log
        for line in log.splitlines():
            if "KiB free" in line or line.startswith(("[mod ]", "[pci ]", "[cpu ]")):
                print(line)
    finally:
        vm.stop()
        vm.cleanup()


def catalog(iso):
    # CPU models exercise runtime dispatch, not a specific motherboard.
    measure(iso, 4, apm=True, modules=["apm"])
    measure(iso, 8, "pentium2", nic="i82557b", usb="piix3-usb-uhci", modules=["e100", "usb-audio"])
    measure(iso, 8, "pentium3", nic="i82558a", usb="pci-ohci", modules=["e100"])
    measure(iso, 8, "athlon", nic="rtl8139", audio="ES1370", modules=["realtek", "es137x"])
    measure(iso, 8, "Opteron_G1", nic="e1000-82544gc", audio="intel-hda", usb="usb-ehci",
            modules=["e1000", "hda"])
    measure(iso, 8, "phenom", nic="e1000e", audio="ich9-intel-hda", modules=["e1000e", "hda"])
    measure(iso, 8, "core2duo", cpus=2, vga="vmware", nic="pcnet", aml=True,
            modules=["pcnet", "svga", "acpi", "battery", "acpi-video", "acpi-lid", "acpi-thermal"])
    measure(iso, 8, "coreduo", nic="usb-net", usb="qemu-xhci", vga="virtio",
            modules=["asix", "cdc-ether", "rtl8152", "virtio-gpu"])
    measure(iso, 8, "pentium2", vga="rage128p", usb="piix3-usb-uhci",
            audio="usb-audio", modules=["rage128", "usb-audio"])
    measure(iso, 8, "pentium3", vga="rv100", modules=["radeon"])


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("iso")
    parser.add_argument("--catalog", action="store_true")
    args = parser.parse_args()
    print(subprocess.check_output(["qemu-system-i386", "--version"], text=True).splitlines()[0])
    for ram in (4, 8):
        measure(args.iso, ram)
        measure(args.iso, ram, nic="e1000", audio="AC97", modules=["e1000", "ac97-intel"])
    if args.catalog:
        catalog(args.iso)
