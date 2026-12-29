"""Use disposable regular files only. Never pass a host device to the adapter."""
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib


def run(*cmd, data=None):
    subprocess.run(cmd, input=data, check=True)


def tables(work, width):
    path = work / "table.img"
    start = 2048
    length = (32 << 20) // width
    last = length + 4095
    with path.open("wb") as f:
        f.truncate((start + length) * width)
    run("mkfs.fat", "-F16", "-n", "SAMPLE", "-S", str(width), "-s", "1",
        f"--offset={start}", path)
    with path.open("r+b") as f:
        f.truncate((last + 1) * width)
    run("mcopy", "-i", f"{path}@@{start * width}", "-", "::VALUE.TXT", data=b"hello")

    def mbr(t, first, size, second=b""):
        e = struct.pack("<4xB3xII", t, first, size) + second
        return bytes(446) + e.ljust(64, b"\0") + b"\x55\xaa"

    def put(at, data):
        with path.open("r+b") as f:
            f.seek(at * width)
            f.write(data)

    def check(mode="read"):
        run(sys.argv[1], path, str(width), mode)

    put(0, mbr(6, start, length))
    check()
    put(0, mbr(15, 1, start + length))
    put(1, mbr(6, start - 1, length))
    check()
    put(1, mbr(6, start - 1, length, struct.pack("<4xB3xII", 5, 0, length)))
    check("reject")
    put(0, mbr(238, 1, last))
    entries = struct.pack("<16s16sQQ", b"type", b"unique", start, start + length - 1)
    entries = entries.ljust(128 * 128, b"\0")

    def header(at, alt, table):
        h = bytearray(struct.pack("<8sIIIIQQQQ16sQIII", b"EFI PART", 65536, 92,
                                  0, 0, at, alt, 64, last - 64, b"identity", table,
                                  128, 128, zlib.crc32(entries)))
        struct.pack_into("<I", h, 16, zlib.crc32(h))
        return h

    backup = last - len(entries) // width
    put(2, entries)
    put(backup, entries)
    put(1, header(1, last, 2))
    put(last, header(last, 1, backup))
    check()
    put(0, mbr(238, 1, last, struct.pack("<4xB3xII", 6, start, length)))
    check("reject")
    put(0, mbr(238, 1, last))
    original = entries
    entries = entries.replace(b"unique", b"second")
    put(backup, entries)
    put(last, header(last, 1, backup))
    check("reject")
    for guid, at in ((b"unique", start + length), (b"second", start + 1)):
        entries = original[:128] + struct.pack("<16s16sQQ", b"type", guid, at, at + 15)
        entries = entries.ljust(len(original), b"\0")
        put(2, entries)
        put(backup, entries)
        put(1, header(1, last, 2))
        put(last, header(last, 1, backup))
        check("reject")
    entries = original
    put(1, header(1, last, 2))
    put(backup, entries)
    put(last, header(last, 1, backup))
    put(2, b"bad")
    check()
    put(last, b"bad")
    check("reject")


with tempfile.TemporaryDirectory() as tmp:
    for size in (512, 4096):
        tables(Path(tmp), size)
    print("MBR, EBR, GPT recovery, CRC rejection and 4K sectors: OK")
    dvd = Path(tmp) / "sample.udf"
    source = Path(tmp) / "dvd"
    (source / "Folder").mkdir(parents=True)
    (source / "Folder/Value.txt").write_bytes(bytes(2046) + b"hello")
    run("genisoimage", "-quiet", "-udf", "-V", "DVD", "-o", dvd, source)
    with dvd.open("r+b") as f:
        f.seek(16 * 2048)
        f.write(bytes(4096))
        f.seek(18 * 2048)
        vrs = f.read(3 * 2048)
        f.seek(16 * 2048)
        f.write(vrs)
    run(sys.argv[1], dvd, "2048", "udf")
    with dvd.open("r+b") as f:
        f.seek(256 * 2048 + 8)
        f.write(b"xx")
    run(sys.argv[1], dvd, "2048", "reject")
    journal = Path(tmp) / "jbd.img"
    run("mkfs.ext4", "-q", "-O", "none,filetype,extent,large_file,has_journal",
        "-b", "4096", journal, "64M")
    for barrier in range(1, 8):
        image = Path(tmp) / f"cut{barrier}.img"
        shutil.copyfile(journal, image)
        assert subprocess.run([sys.argv[1], image, "512", f"cut-{barrier}"]).returncode == 42
        if barrier == 4:
            linux = Path(tmp) / "linux-replay.img"
            shutil.copyfile(image, linux)
            run("e2fsck", "-E", "journal_only", "-p", linux)
            run("e2fsck", "-fn", linux)
            assert b"committed" in subprocess.check_output(["debugfs", "-R", "ls /", linux])
        run(sys.argv[1], image, "512", f"replay-{int(barrier >= 4)}")
        run("e2fsck", "-fn", image)
        image.unlink()
    run(sys.argv[1], journal, "512", "write")
    run(sys.argv[1], journal, "512", "fragment")
    assert b"(ETB0)" in subprocess.check_output(["debugfs", "-R", "stat /fragment", journal])
    run("e2fsck", "-fn", journal)
    small = Path(tmp) / "small.img"
    run("mkfs.ext2", "-q", "-b", "1024", small, "4M")
    run(sys.argv[1], small, "512", "full")
    run("e2fsck", "-fn", small)
    with small.open("r+b") as f:
        f.seek(1024 + 58)
        f.write(b"\0\0")
    run(sys.argv[1], small, "512", "dirty")
    fat = Path(tmp) / "small-fat.img"
    run("mkfs.fat", "-C", "-F16", "-s", "1", fat, "4096")
    run(sys.argv[1], fat, "512", "full")
    run("fsck.fat", "-n", fat)
    exfat = Path(tmp) / "external.exfat"
    with exfat.open("xb") as f:
        f.truncate(64 << 20)
    run("mkfs.exfat", "-L", "PORTABLE", exfat)
    run(sys.argv[1], exfat, "512", "write")
    run("fsck.exfat", "-n", exfat)
    # Leave real, nonzero data behind an exFAT stream's initialized prefix.
    with exfat.open("r+b") as f:
        start = f.read().index("Long shared nam".encode("utf-16le")) - 66
        f.seek(start)
        entry = bytearray(f.read(128))
        assert entry[0:2] == b"\x85\x03" and entry[32] == 0xc0
        struct.pack_into("<Q", entry, 40, 1024)
        checksum = 0
        for byte in entry[:2] + entry[4:]:
            checksum = ((checksum >> 1) + (checksum << 15) + byte) & 0xffff
        struct.pack_into("<H", entry, 2, checksum)
        f.seek(start)
        f.write(entry)
    run(sys.argv[1], exfat, "512", "valid-length")
    run("fsck.exfat", "-n", exfat)
    with exfat.open("r+b") as f:
        f.seek(11 * 512)
        f.write(b"bad!")
    run(sys.argv[1], exfat, "512", "reject")
    for bits in ("16", "32"):
        image = Path(tmp) / f"fat{bits}.img"
        run("mkfs.fat", "-C", "-F", bits, image, "65536")
        run(sys.argv[1], image, "512", "write")
        run("fsck.fat", "-n", image)
        result = subprocess.check_output(["mtype", "-i", image,
                                          "::Demo Folder/Long shared name.txt"])
        assert result[1021:1028] == b"changed" and len(result) == 270 * 1024 + 123
    for size in (1024, 4096):
        linux = Path(tmp) / f"linux{size}.img"
        root = Path(tmp) / f"root{size}"
        root.mkdir()
        (root / "sample.txt").write_text("hello")
        run("mkfs.ext4", "-q", "-b", str(size), "-d", root, "-O", "metadata_csum,64bit", linux, "32M")
        run(sys.argv[1], linux, "512", "linux-ext4")
        with linux.open("r+b") as f:
            f.seek(1024 + 120)
            f.write(b"bad-label")
        run(sys.argv[1], linux, "512", "reject")
        inline = Path(tmp) / f"inline{size}.img"
        run("mkfs.ext4", "-q", "-O", "none,filetype,extent,large_file",
            "-b", str(size), inline, "32M")
        run(sys.argv[1], inline, "512", "write")
        run("e2fsck", "-fn", inline)
        image = Path(tmp) / f"ext{size}.img"
        run("mkfs.ext2", "-q", "-b", str(size), image, "32M")
        run(sys.argv[1], image, "512", "write")
        run("e2fsck", "-fn", image)
        result = subprocess.check_output(["debugfs", "-R",
                                          'cat "/Demo Folder/Long shared name.txt"', image])
        assert result[1021:1028] == b"changed" and len(result) == 270 * 1024 + 123
