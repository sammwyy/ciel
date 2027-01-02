#!/usr/bin/env python3
"""Ensure the boot image cannot load the retired ring-0 application ABI."""

import argparse
import configparser
from pathlib import Path
import struct
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--kernel", default="build/ciel.elf")
    parser.add_argument("--iso", default="build/ciel.iso")
    parser.add_argument("--members", default="build/live.list")
    parser.add_argument("--profile", default="full")
    parser.add_argument("--winrun", type=int, choices=(0, 1), default=1)
    args = parser.parse_args()

    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run(["xorriso", "-osirrox", "on", "-indev", args.iso, "-extract",
                        "/", tmp], check=True, stderr=subprocess.DEVNULL)
        names = {str(p.relative_to(tmp)) for p in Path(tmp).rglob("*") if p.is_file()}
        assert names == set(Path(args.members).read_text().splitlines()) | {
            "boot/ciel-boot.img", "boot/ciel-efi.img", "boot.catalog", "system/live.id"}, names
        assert not any(n.startswith("tests/") for n in names)
        assert not names.intersection({"apps/image_viewer.app/assets/demo.bmp",
                                       "apps/document_viewer.app/assets/coast.pdf",
                                       "apps/media_player.app/assets/demo.wav",
                                       "apps/media_player.app/assets/cover.jpg"})
        minimal = args.profile == "minimal"
        if not minimal:
            assert {"system/fonts/reader.bin", "system/fonts/OFL.txt"} <= names
        apps = Path(__file__).resolve().parents[2] / "apps"
        expected = {path.parent.name for path in apps.glob("*/manifest")}
        if minimal:
            expected = {"winrun"}
        if args.profile == "desktop":
            expected -= {"surftable", "snake", "floe", "prism", "boxshift", "chess", "minefield",
                         "mahjong", "freecell", "klondike", "spider",
                         "hello_triangle", "hello_cube", "fractals", "shaders", "nyancat"}
        if not args.winrun:
            expected.discard("winrun")
        assert ("system/registry/runners/winrun" in names) == bool(args.winrun)
        assert any(n.startswith("system/lib/win/") for n in names) == bool(args.winrun)
        if args.profile in ("desktop", "minimal"):
            assert "system/sounds/sky.sf2" not in names
        for app in expected:
            manifest = configparser.ConfigParser(interpolation=None)
            manifest.read(apps / app / "manifest")
            entry = manifest["desktop"]["exec"]
            assert {f"apps/{app}.app/{file}" for file in ("manifest", entry)} <= names
        tools = {"system/bin/corebox.elf", "system/bin/netutils.elf", "system/bin/shell.elf",
                 "system/bin/svcmgr.elf", "system/bin/service.elf"}
        if not minimal:
            tools |= {"system/bin/file_dialog.elf", "system/bin/dialog.elf",
                      "system/bin/desktop.elf"}
            assert {"system/lib/libimage.so.1", "system/lib/libaudio.so.1",
                    "system/lib/libbmp.so.1", "system/lib/libwav.so.1",
                    "system/lib/libui.so.1", "system/lib/libgfx.so.1",
                    "system/lib/libfont.so.1", "system/lib/libpkg.so.1",
                    "system/lib/libdiskfmt.so.1",
                    "system/registry/libraries.idx"} <= names
        assert {n for n in names if n.startswith("system/bin/")} == tools
        for name in names:
            path = Path(name)
            if name.startswith(("boot/", "system/docs/", "system/registry/")) or name in (
                    "boot.catalog", "system/live.id"):
                continue
            if path.parts[0] == "apps":
                assert path.parts[1] in {f"{app}.app" for app in expected}, path
                if path.name == "manifest" or path.parent.name == "assets":
                    continue
            if name == "system/firmware/rtw8821c_fw.bin":
                assert (Path(tmp) / path).read_bytes() == Path("third_party/rtl8821ce/rtw8821c_fw.bin").read_bytes()
                continue
            if name in ("system/fonts/reader.bin", "system/fonts/OFL.txt"):
                assert (Path(tmp) / path).read_bytes() == (apps / "surftable" / path.name).read_bytes()
                continue
            if name.startswith("system/fonts/") and path.suffix in (".ttf", ".psf"):
                assert (Path(tmp) / path).read_bytes() == (Path("resources/fonts") / path.name).read_bytes()
                continue
            if name == "system/certs/mozilla-roots.pem":
                assert (Path(tmp) / path).read_bytes() == Path("libraries/libtls/cacert.pem").read_bytes()
                continue
            if name == "system/sounds/sky.sf2":
                bank = (Path(tmp) / path).read_bytes()
                assert bank[:4] == b"RIFF" and bank[8:12] == b"sfbk"
                continue
            if name.startswith("system/drivers/"):
                assert name in ("system/drivers/network/e1000.ko", "system/drivers/network/rtl8821ce.ko",
                                "system/drivers/network/realtek.ko", "system/drivers/network/pcnet.ko",
                                "system/drivers/network/e100.ko", "system/drivers/network/3c59x.ko",
                                "system/drivers/network/e1000e.ko", "system/drivers/network/rhine.ko",
                                "system/drivers/network/cdc-ether.ko", "system/drivers/network/b44.ko",
                                "system/drivers/network/asix.ko", "system/drivers/network/nforce-net.ko",
                                "system/drivers/network/rtl8152.ko",
                                "system/drivers/audio/ac97-intel.ko", "system/drivers/audio/hda.ko",
                                "system/drivers/audio/ac97-via.ko", "system/drivers/audio/usb-audio.ko",
                                "system/drivers/audio/es137x.ko", "system/drivers/audio/sb16.ko",
                                "system/drivers/video/virtio-gpu.ko", "system/drivers/video/svga.ko",
                                "system/drivers/video/rage128.ko", "system/drivers/video/radeon.ko",
                                "system/drivers/video/vbva.ko",
                                "system/drivers/input/synaptics.ko", "system/drivers/input/alps.ko",
                                "system/drivers/power/apm.ko", "system/drivers/power/acpi.ko",
                                "system/drivers/power/battery.ko",
                                "system/drivers/power/acpi-lid.ko", "system/drivers/power/acpi-video.ko",
                                "system/drivers/power/acpi-thermal.ko")
                elf_type = 1  # ET_REL
            elif path.parent.name == "lib" or path.parent == Path("system/lib/win"):
                assert ".so" in path.name, path
                elf_type = 3  # ET_DYN
            else:
                assert path.suffix == ".elf", path
                elf_type = 2  # ET_EXEC
            header = (Path(tmp) / path).read_bytes()[:20]
            assert header[:4] == b"\x7fELF", path
            assert struct.unpack_from("<H", header, 16)[0] == elf_type, path
    symbols = subprocess.check_output(["nm", "-g", args.kernel], text=True)
    for forbidden in ("desktop_start", "selftest_run", "ciel_abi_build", "load_native_apps",
                      "apps_register", "image_decode", "audio_decoder_open"):
        assert forbidden not in symbols, forbidden
    print(f"{args.profile} image, WINRUN={args.winrun}: members and ELF isolation OK")


if __name__ == "__main__":
    main()
