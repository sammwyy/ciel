#!/usr/bin/env python3
"""Package El Torito boot code and a separate, explicit Live filesystem."""

import argparse
import hashlib
import pathlib
import struct
import subprocess
import sys
import tempfile
import uuid
import zlib

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / "uefi"))
from esp import esp_image

SECTOR = 2048
LOADER_SECTORS = 2


def symbols(kernel):
    output = subprocess.check_output(["nm", "-n", str(kernel)], text=True)
    return {parts[2]: int(parts[0], 16) for line in output.splitlines()
            if len(parts := line.split()) == 3}


def sector_pad(data):
    return data + bytes((-len(data)) % SECTOR)


def hybrid(iso, image, identity):
    mbr = image.with_suffix(".mbr")
    subprocess.run(["nasm", "-f", "bin", pathlib.Path(__file__).with_name("mbr.asm"),
                    "-o", mbr], check=True)
    sector = bytearray(mbr.read_bytes())
    assert len(sector) == 512
    with open(iso, "r+b") as stream:
        stream.seek(17 * SECTOR)
        record = stream.read(SECTOR)
        assert record[:7] == b"\0CD001\1"
        catalog, = struct.unpack_from("<I", record, 71)
        stream.seek(catalog * SECTOR + 40)
        loader, = struct.unpack("<I", stream.read(4))
        stream.seek(catalog * SECTOR + 64)
        section = stream.read(64)
        if section[:2] == b"\x91\xef":
            size, start = struct.unpack_from("<HI", section, 38)
            struct.pack_into("<B3sB3sII", sector, 446, 0, b"\xfe\xff\xff", 0xef,
                             b"\xfe\xff\xff", start * 4, size)
        stream.seek(loader * SECTOR + 12)
        assert struct.unpack("<I", stream.read(4))[0] == loader
        stream.seek(512)
        crc = 0
        while chunk := stream.read(65536):
            crc = zlib.crc32(chunk, crc)
        sector[352:384] = identity.encode("ascii")
        struct.pack_into("<I", sector, 392, loader * 4)
        struct.pack_into("<I", sector, 428, crc)
        struct.pack_into("<I", sector, 432, zlib.crc32(sector))
        stream.seek(0)
        stream.write(sector)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("kernel", type=pathlib.Path)
    parser.add_argument("members", type=pathlib.Path)
    parser.add_argument("loader", type=pathlib.Path)
    parser.add_argument("image", type=pathlib.Path)
    parser.add_argument("--data-uuid", type=uuid.UUID)
    parser.add_argument("--installed", action="store_true", help="require an authenticated profile")
    parser.add_argument("--root", default="live")
    parser.add_argument("--boot", choices=("fast", "normal", "verbose"), default="normal")
    parser.add_argument("--sb16", choices=("8", "16"),
                        help="declare an assigned SB16 at 220h, IRQ 5, DMA 1/5")
    parser.add_argument("--timeout", type=int, choices=range(31), default=3)
    parser.add_argument("--iso", required=True)
    parser.add_argument("--tree", type=pathlib.Path)
    parser.add_argument("--efi", type=pathlib.Path)
    args = parser.parse_args()
    if args.installed and not args.data_uuid:
        parser.error("--installed requires --data-uuid")

    addresses = symbols(args.kernel)
    assert addresses["__kernel_start"] == 0x100000
    assert addresses["__kernel_end"] < 0x600000

    kernel_binary = args.image.with_suffix(".kernel.bin")
    ap_binary = args.image.with_suffix(".ap.bin")
    subprocess.run(["objcopy", "-O", "binary", "--remove-section=.trampoline",
                    str(args.kernel), str(kernel_binary)], check=True)
    subprocess.run(["objcopy", "-O", "binary", "--only-section=.trampoline",
                    str(args.kernel), str(ap_binary)], check=True)

    payload = sector_pad(kernel_binary.read_bytes())
    tree = args.tree or args.members.parent / "rootfs"
    files = {name: tree / name for name in args.members.read_text().splitlines()}
    digest = hashlib.sha256(payload)
    for name, path in sorted(files.items()):
        digest.update(name.encode() + b"\0")
        with path.open("rb") as src:
            digest.update(hashlib.file_digest(src, "sha256").digest())
    marker = args.image.with_suffix(".id")
    marker.write_text(digest.hexdigest()[:32])
    files["system/live.id"] = marker
    index = files.get("system/registry/drivers.idx")
    index_hash = hashlib.sha256(index.read_bytes()).digest() if index else bytes(32)
    selector = "live:" + marker.read_text() if args.root == "live" else (
        "UUID=" + uuid.UUID(args.root.removeprefix("UUID=")).hex)
    cmd = "root=" + selector
    if args.data_uuid:
        cmd += (" ciel.auth=" if args.installed else " ciel.data=") + args.data_uuid.hex
    cmd += " ciel.boot=" + args.boot
    if args.sb16:
        cmd += " sb16=" + args.sb16
    assert len(cmd) + len("ciel.mode=text ") < 128
    trampoline = sector_pad(ap_binary.read_bytes())
    assert len(trampoline) == SECTOR

    assert 0x100000 + len(payload) <= addresses["__kernel_end"]
    assert len(payload) // SECTOR <= 0xffff
    defines = {
        "LOADER_SECTORS": LOADER_SECTORS,
        "MENU_TICKS": args.timeout * 18,
        "HAS_SELFTEST": int("selftest_run" in addresses),
        "HANDOFF": addresses.get("__boot_info_version", 5),
        "HAS_APM": int("system/drivers/power/apm.ko" in files),
        "KERNEL_SECTORS": len(payload) // SECTOR,
        "KERNEL_END": addresses["__kernel_end"],
        "BSS_START": addresses["__bss_start"],
        "BSS_END": addresses["__bss_end"],
        "KERNEL_ENTRY": addresses["_start"],
    }
    command = ["nasm", "-f", "bin"]
    command += [f'-DROOT_CMD="{cmd}"', "-DINDEX_HASH=" + ",".join(map(str, index_hash))]
    command += ["-D%s=%d" % (key, value) for key, value in defines.items()]
    command += [str(args.loader), "-o", str(args.image.with_suffix(".stage.bin"))]
    subprocess.run(command, check=True)
    stage = args.image.with_suffix(".stage.bin").read_bytes()
    assert len(stage) == LOADER_SECTORS * SECTOR
    args.image.write_bytes(stage + payload + trampoline)
    files["boot/ciel-boot.img"] = args.image
    efi_options = []
    if args.efi:
        esp = args.image.with_suffix(".esp")
        esp.write_bytes(esp_image(args.efi.read_bytes(), payload, trampoline, addresses, cmd, index_hash))
        files["boot/ciel-efi.img"] = esp
        efi_options = ["-eltorito-alt-boot", "-e", "boot/ciel-efi.img", "-no-emul-boot"]
    # The protected /apps mount exists even in a console-only image. Never
    # graft the staging directory, which can contain stale bundles.
    with tempfile.TemporaryDirectory() as empty:
        if not any(name.startswith("apps/") for name in files):
            files["apps"] = empty
        subprocess.run(["xorriso", "-as", "mkisofs", "-quiet", "-J", "-o", args.iso,
                        "-volid", "CIEL", "--modification-date=2000010100000000",
                        "--set_all_file_dates", "2000010100000000", "-b", "boot/ciel-boot.img",
                        "-no-emul-boot", "-boot-load-size", str(LOADER_SECTORS * 4), "-boot-info-table",
                        *efi_options, "-graft-points", *[f"/{name}={path}" for name, path in sorted(files.items())]],
                       check=True)
    if args.root == "live":
        hybrid(args.iso, args.image, marker.read_text())


if __name__ == "__main__":
    main()
