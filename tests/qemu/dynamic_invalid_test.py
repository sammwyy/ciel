#!/usr/bin/env python3
"""Boot altered initrds and ensure corrupt shared objects fail without a panic."""

import argparse
import io
import pathlib
import struct
import subprocess
import tarfile
import tempfile

from qemu_test import Ciel


def program_headers(image):
    phoff = struct.unpack_from("<I", image, 28)[0]
    phsize, count = struct.unpack_from("<HH", image, 42)
    assert phsize == 32 and phoff + phsize * count <= len(image)
    for i in range(count):
        yield struct.unpack_from("<IIIIIIII", image, phoff + i * phsize)


def invalid_relocation(image):
    headers = list(program_headers(image))
    dynamic = next(ph for ph in headers if ph[0] == 2)
    jmprel = next(value for tag, value in struct.iter_unpack(
        "<II", image[dynamic[1]:dynamic[1] + dynamic[4]]) if tag == 23)
    segment = next(ph for ph in headers if ph[0] == 1 and
                   ph[2] <= jmprel and jmprel - ph[2] + 8 <= ph[4])
    offset = segment[1] + jmprel - segment[2]
    assert image[offset + 4] == 7  # R_386_JUMP_SLOT
    struct.pack_into("<I", image, offset, 0xc0100000)
    return image


def missing_dependency(image):
    before = b"libcielstate.so"
    after = b"libcielbogus.so"
    assert len(before) == len(after) and image.count(before) >= 1
    return image.replace(before, after)

def invalid_initializer(image):
    dynamic = next(ph for ph in program_headers(image) if ph[0] == 2)
    for i in range(dynamic[4] // 8):
        entry = dynamic[1] + i * 8
        if struct.unpack_from("<I", image, entry)[0] == 27:
            struct.pack_into("<I", image, entry + 4, 4096)
            return image
    raise AssertionError("library has no initializer array")

def invalid_gnu_hash(image):
    headers = list(program_headers(image))
    dynamic = next(ph for ph in headers if ph[0] == 2)
    gnu_hash = next(value for tag, value in struct.iter_unpack(
        "<II", image[dynamic[1]:dynamic[1] + dynamic[4]])
        if tag == 0x6ffffef5)
    segment = next(ph for ph in headers if ph[0] == 1 and
                   ph[2] <= gnu_hash and gnu_hash - ph[2] + 16 <= ph[4])
    offset = segment[1] + gnu_hash - segment[2]
    struct.pack_into("<I", image, offset, 0xffffffff)
    return image

def invalid_tls(image):
    phoff = struct.unpack_from("<I", image, 28)[0]
    phsize, count = struct.unpack_from("<HH", image, 42)
    for i in range(count):
        entry = phoff + i * phsize
        if struct.unpack_from("<I", image, entry)[0] == 7:
            struct.pack_into("<I", image, entry + 20, 4097)
            return image
    raise AssertionError("library has no PT_TLS")

def invalid_tls_import(image):
    headers = list(program_headers(image))
    dynamic = next(ph for ph in headers if ph[0] == 2)
    rel = next(value for tag, value in struct.iter_unpack(
        "<II", image[dynamic[1]:dynamic[1] + dynamic[4]]) if tag == 17)
    segment = next(ph for ph in headers if ph[0] == 1 and
                   ph[2] <= rel and rel - ph[2] + 8 <= ph[4])
    offset = segment[1] + rel - segment[2]
    info = struct.unpack_from("<I", image, offset + 4)[0]
    assert info & 255 == 35  # R_386_TLS_DTPMOD32
    struct.pack_into("<I", image, offset + 4, 128 << 8 | 35)
    return image

def invalid_large_segment(image):
    phoff = struct.unpack_from("<I", image, 28)[0]
    phsize, count = struct.unpack_from("<HH", image, 42)
    for i in range(count):
        offset = phoff + i * phsize
        if struct.unpack_from("<I", image, offset)[0] == 1:
            struct.pack_into("<I", image, offset + 20, 0x300000)
            return image
    raise AssertionError("library has no PT_LOAD")

def version_definition(image, missing):
    headers = list(program_headers(image))
    dynamic = next(ph for ph in headers if ph[0] == 2)
    verdef = next(value for tag, value in struct.iter_unpack(
        "<II", image[dynamic[1]:dynamic[1] + dynamic[4]])
        if tag == 0x6ffffffc)
    segment = next(ph for ph in headers if ph[0] == 1 and
                   ph[2] <= verdef and verdef - ph[2] + 20 <= ph[4])
    first = segment[1] + verdef - segment[2]
    second = first + struct.unpack_from("<I", image, first + 16)[0]
    assert struct.unpack_from("<H", image, second + 4)[0] == 2
    if not missing:
        struct.pack_into("<I", image, second + 12, 0xfffffff0)
        return image
    before, after = b"CIEL_1\x00", b"CIEL_9\x00"
    assert image.count(before) >= 1 and len(before) == len(after)
    image[:] = image.replace(before, after)
    hash_value = 0
    for ch in b"CIEL_9":
        hash_value = (hash_value << 4) + ch
        high = hash_value & 0xf0000000
        if high:
            hash_value ^= high >> 24
        hash_value &= ~high
    struct.pack_into("<I", image, second + 8, hash_value)
    return image

def invalid_version_requirement(image):
    headers = list(program_headers(image))
    dynamic = next(ph for ph in headers if ph[0] == 2)
    verneed = next(value for tag, value in struct.iter_unpack(
        "<II", image[dynamic[1]:dynamic[1] + dynamic[4]])
        if tag == 0x6ffffffe)
    segment = next(ph for ph in headers if ph[0] == 1 and
                   ph[2] <= verneed and verneed - ph[2] + 16 <= ph[4])
    offset = segment[1] + verneed - segment[2]
    struct.pack_into("<I", image, offset + 8, 0xfffffff0)
    return image


def boot_variant(source, kernel, loader, modes, temp):
    archive_path = temp / "ramfs.tar"
    with tarfile.open(source) as archive, tarfile.open(
            archive_path, "w", format=tarfile.USTAR_FORMAT) as output:
        assert modes.keys() <= set(archive.getnames()), modes
        for member in archive:
            data = archive.extractfile(member).read()
            if member.name in modes:
                transform, _ = modes[member.name]
                data = transform(bytearray(data))
            output.addfile(member, io.BytesIO(data))

    image = temp / "ciel-boot.img"
    subprocess.run(["python3", "boot/bios/build_image.py", str(kernel),
                    str(archive_path), str(loader), str(image)], check=True)
    iso = temp / "invalid.iso"
    subprocess.run([
        "xorriso", "-as", "mkisofs", "-o", str(iso), "-volid", "CIEL",
        "--modification-date=2000010100000000",
        "--set_all_file_dates", "2000010100000000",
        "-b", "boot/ciel-boot.img", "-no-emul-boot", "-boot-load-size", "4",
        "-boot-info-table", "-graft-points", f"/boot/ciel-boot.img={image}",
    ], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True)
    vm = Ciel(str(iso), mem=16, verbose=False)
    try:
        vm.start()
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("[tty] text console ready", timeout=30), vm.serial()
        for _, name in modes.values():
            if name in ("chainprobe", "versionprobe"):
                # An invalid load-time dependency must prevent the process from
                # starting. The next valid command proves the TTY recovered.
                start = len(vm.serial())
                vm.line(f"run /tests/{name}.elf")
                vm.run_program("hello", status=17)
                log = vm.serial()[start:]
                assert log.count("[proc] spawned pid") == 1, (name, log)
            else:
                # dlopen fails inside the already running process.
                log = vm.run_program(name, status=1)
                assert "[ld  ] rejected" in log, (name, log)
    finally:
        vm.stop()
        vm.cleanup()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--kernel", default="build/ciel-test.elf")
    parser.add_argument("--initrd", default="build/ramfs-test.tar")
    parser.add_argument("--loader", default="boot/bios/loader.asm")
    args = parser.parse_args()
    # Independent programs can share one boot. Variants of the same
    # dependency need separate images because loaded objects are cached.
    chain = "tests/lib/libcielchain.so"
    version = "tests/lib/libcielversioned.so"
    variants = [
        {chain: (invalid_relocation, "chainprobe"),
         version: (lambda data: version_definition(data, False), "versionprobe"),
         "tests/lib/libcieltls.so": (invalid_tls, "tlsprobe")},
        {chain: (missing_dependency, "chainprobe"),
         version: (lambda data: version_definition(data, True), "versionprobe"),
         "tests/lib/libcielconsumer.so": (invalid_tls_import, "gd_consumer_probe")},
        {chain: (invalid_initializer, "chainprobe"),
         "tests/versionprobe.elf": (invalid_version_requirement, "versionprobe"),
         "tests/lib/libciellarge.so": (invalid_large_segment, "largeprobe")},
        {"tests/lib/libcielstate.so": (invalid_gnu_hash, "chainprobe")},
    ]
    for modes in variants:
        with tempfile.TemporaryDirectory(prefix="ciel-invalid-so-") as path:
            boot_variant(args.initrd, pathlib.Path(args.kernel),
                         pathlib.Path(args.loader), modes, pathlib.Path(path))
    print("invalid library relocation, dependency, initializer, GNU hash, "
          "TLS, version metadata and oversized segments rejected: OK")


if __name__ == "__main__":
    main()
