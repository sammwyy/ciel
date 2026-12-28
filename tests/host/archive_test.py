"""Cross-check Ciel's archive readers against Python writers and damaged input."""
import bz2
import gzip
import io
import lzma
from pathlib import Path
import random
import shutil
import stat
import struct
import subprocess
import tarfile
import tempfile
import zipfile


class Pipe(io.BytesIO):
    def seek(self, *args):
        raise io.UnsupportedOperation("streaming writer")


def zip_bytes(entries, pipe=False, link=False):
    buf = Pipe() if pipe else io.BytesIO()
    with zipfile.ZipFile(buf, "w") as z:
        for name, data in entries:
            info = zipfile.ZipInfo(name)
            if link:
                info.external_attr = stat.S_IFLNK << 16
            z.writestr(info, data, zipfile.ZIP_DEFLATED if len(data) > 512 else zipfile.ZIP_STORED)
        z.comment = b"a" * 4096
    return buf.getvalue()


def tar_bytes(entries, link=False):
    buf = io.BytesIO()
    with tarfile.open(mode="w", fileobj=buf, format=tarfile.USTAR_FORMAT) as t:
        for name, data in entries:
            info = tarfile.TarInfo(name)
            info.size = len(data)
            if link:
                info.type = tarfile.SYMTYPE
                info.linkname = "target"
            t.addfile(info, io.BytesIO(data))
    return buf.getvalue()


with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "visit"
    subprocess.run(["make", "-s", "-f", "tests/host/archive.mk"], check=True)
    subprocess.run(["cc", "-Wall", "-Werror", "-Os", "-Ilibraries/archive/include",
                    "-Isdk/include/uapi", "-Ilibraries/libdeflate/include",
                    "-Ilibraries/libbzip2/include", "-Ilibraries/liblzma/include",
                    "-Ilibraries/libzstd/include",
                    "-Wl,--gc-sections", "-x", "c", "-", "-x", "none", "build/tests/archive/formats.a",
                    "-o", exe], check=True, input=b"""
#include <bzip2.h>
#include <fcntl.h>
#include <lzma.h>
#include <tar.h>
#include <zip.h>
#include <zstd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static int entry(void *ctx, const char *path, unsigned size, int dir) {
    return printf("%s %u %d\\n", path, size, dir) < 0;
}
static int data(void *ctx, const void *p, unsigned n) {
    return ctx || fwrite(p, 1, n, stdout) != n;
}
static int pull(void *ctx, void *dst, unsigned n) {
    return fread(dst, 1, n > 137 ? 137 : n, stdin);
}
typedef struct {
    const char *path;
    const unsigned char *data;
    uint32_t size;
    int dir;
} item_t;
typedef struct {
    const item_t *items;
    unsigned count, idx;
    uint32_t pos;
    int truncate;
} src_t;
static int src_next(void *ctx, char *path, unsigned cap, uint32_t *size, int *dir) {
    src_t *s = ctx;
    if (s->idx >= s->count) return 0;
    const item_t *it = &s->items[s->idx++];
    if (strlen(it->path) >= cap) return -1;
    strcpy(path, it->path);
    *size = it->size;
    *dir = it->dir;
    s->pos = 0;
    return 1;
}
static int src_read(void *ctx, void *dst, unsigned bytes) {
    src_t *s = ctx;
    const item_t *it = &s->items[s->idx - 1];
    uint32_t avail = it->size - s->pos;
    if (s->truncate && avail <= 16) return 0;
    if (bytes > avail) bytes = avail;
    if (bytes > 73) bytes = 73;
    memcpy(dst, it->data + s->pos, bytes);
    s->pos += bytes;
    return (int)bytes;
}
int main(int argc, char **argv) {
    if (!strcmp(argv[1], "filter")) {
        codec_stream_t io = {NULL, pull, data};
        if (argc == 5) {
            unsigned limit = atoi(argv[3]), memory = atoi(argv[4]);
            switch (atoi(argv[2])) {
            case ARCHIVE_BZIP2: return !!bzip2_decompress(io, limit, memory);
            case ARCHIVE_XZ: return !!xz_decompress(io, limit, memory);
            case ARCHIVE_ZSTD: return !!zstd_decompress(io, limit, memory);
            case ARCHIVE_LZMA: return !!lzma_decompress(io, limit, memory);
            }
        }
        return !!(argc == 3 ? archive_compress(io, atoi(argv[2])) :
                  archive_decompress(io, atoi(argv[2]), atoi(argv[3])));
    }
    if (!strcmp(argv[1], "write")) {
        int fd = open(argv[3], O_RDWR | O_CREAT | O_TRUNC, 0600);
        if (fd < 0) return 2;
        static unsigned char big[131328];
        for (unsigned i = 0; i < sizeof(big); i++) big[i] = (unsigned char)(i & 255);
        static char longpath[110];
        memset(longpath, 'a', 60);
        longpath[60] = '/';
        memset(longpath + 61, 'b', 48);
        longpath[109] = 0;
        const char *mode = argv[2];
        item_t good[] = {
            {"dir", NULL, 0, 1},
            {"dir/empty", (const unsigned char *)"", 0, 0},
            {longpath, (const unsigned char *)"tiny", 4, 0},
            {"sub/data", big, sizeof(big), 0},
        };
        item_t badpath[] = {{"../escape", (const unsigned char *)"x", 1, 0}};
        item_t baddir[] = {{"dir", (const unsigned char *)"x", 1, 1}};
        src_t s = {good, 4, 0, 0, 0};
        int opt = atoi(argv[4]);
        if (argc > 5 && !strcmp(argv[5], "empty")) s.count = 0;
        else if (argc > 5 && !strcmp(argv[5], "badpath")) { s.items = badpath; s.count = 1; }
        else if (argc > 5 && !strcmp(argv[5], "baddir")) { s.items = baddir; s.count = 1; }
        else if (argc > 5 && !strcmp(argv[5], "trunc")) { s.truncate = 1; }
        archive_source_t src = {&s, src_next, src_read};
        zip_options_t options = {opt, argc > 6 ? argv[6] : NULL};
        int rc = mode[0] == 'z' ? zip_write(fd, &options, src) : tar_write(fd, opt, src);
        close(fd);
        return !!rc;
    }
    archive_sink_t sink = {argc > 4 && !strcmp(argv[4], "abort") ? argv : NULL, entry, data};
    zip_options_t options = {.password = argc > 5 ? argv[5] : NULL};
    if (argv[1][0] == 'z')
        return -zip_read(0, atoi(argv[2]), atoi(argv[3]), sink, &options);
    return !!tar_read(0, atoi(argv[2]), atoi(argv[3]), sink);
}
""")

    def visit(fmt, raw, ok=False, entries=3, limit=200000, abort=False, password=None, error=1):
        path = Path(tmp) / "sample"
        path.write_bytes(raw)
        with path.open("rb") as fp:
            result = subprocess.run([exe, fmt, str(entries), str(limit), "abort" if abort else "read"]
                                    + ([password] if password else []),
                                    stdin=fp, stdout=subprocess.PIPE)
            assert fp.tell() == 0
        assert result.returncode == (0 if ok else error), (fmt, len(raw), result.returncode)
        return result.stdout

    items = [("empty", b""), ("a" * 60 + "/" + "b" * 48, b"tiny"),
             ("sub/data", bytes(range(256)) * 513)]
    expected = b"".join(f"{name} {len(data)} 0\n".encode() + data for name, data in items)
    size = sum(len(data) for _, data in items)
    for fmt, make in (("zip", zip_bytes), ("tar", tar_bytes)):
        assert not visit(fmt, make([]), True, entries=0, limit=0)
        image = make(items)
        for raw in (image, zip_bytes(items, pipe=True) if fmt == "zip" else gzip.compress(image)):
            assert visit(fmt, raw, True, limit=size) == expected
            visit(fmt, raw, entries=2)
            visit(fmt, raw, limit=size - 1)
            visit(fmt, raw, abort=True)
            visit(fmt, raw[:-1])
        for name in ("../outside", "a/../b", "/path", "./x", "a//b", "a\\b", "a:b", "x" * 64):
            assert not visit(fmt, make([(name, b"x")]))
        assert not visit(fmt, make([("link", b"")], link=True))

    bad = bytearray(zip_bytes([("value", b"unique plain bytes")]))
    bad[bad.index(b"plain")] ^= 1
    visit("zip", bad)
    bad = bytearray(zip_bytes(items, pipe=True))
    bad[bad.index(b"PK\x07\x08") + 4] ^= 1
    visit("zip", bad)
    bad = bytearray(zip_bytes(items))
    bad[30] ^= 1
    assert not visit("zip", bad)
    bad = bytearray(tar_bytes(items))
    bad[0] ^= 1
    assert not visit("tar", bad)
    visit("tar", tar_bytes([("a", b"")])[:1024])
    bad = bytearray(gzip.compress(tar_bytes(items)))
    bad[-8] ^= 1
    visit("tar", bad)

    long_name = "a" * 60 + "/" + "b" * 48
    big_data = bytes(range(256)) * 513
    want_out = (
        b"dir 0 1\ndir/empty 0 0\n"
        + f"{long_name} 4 0\ntiny".encode()
        + f"sub/data {len(big_data)} 0\n".encode()
        + big_data
    )
    for fmt, opt in [("zip", m) for m in (0, 8, 12, 14, 93)] + [("tar", m) for m in range(5)]:
        out = Path(tmp) / f"created-{fmt}-{opt}"
        subprocess.run([exe, "write", fmt, out, str(opt)], check=True)
        raw = out.read_bytes()
        assert visit(fmt, raw, True, entries=4, limit=len(big_data) + 4) == want_out
        if fmt == "zip" and opt != 93:
            with zipfile.ZipFile(io.BytesIO(raw), "r") as z:
                assert z.testzip() is None
                names = z.namelist()
                assert names == ["dir/", "dir/empty", long_name, "sub/data"]
                assert z.read("dir/empty") == b""
                assert z.read(long_name) == b"tiny"
                assert z.read("sub/data") == big_data
        elif fmt == "tar":
            if opt == 4:
                raw = subprocess.check_output(["zstd", "-dc"], input=raw)
            with tarfile.open(fileobj=io.BytesIO(raw), mode="r:*") as t:
                members = t.getmembers()
                assert [m.name for m in members] == ["dir", "dir/empty", long_name, "sub/data"]
                assert members[0].isdir()
                assert t.extractfile(members[1]).read() == b""
                assert t.extractfile(members[2]).read() == b"tiny"
                assert t.extractfile(members[3]).read() == big_data
        empty_out = Path(tmp) / f"empty-{fmt}-{opt}"
        subprocess.run([exe, "write", fmt, empty_out, str(opt), "empty"], check=True)
        assert not visit(fmt, empty_out.read_bytes(), True, entries=0, limit=0)
        for bad_kind in ("badpath", "baddir", "trunc"):
            r = subprocess.run([exe, "write", fmt, Path(tmp) / "bad", str(opt), bad_kind])
            assert r.returncode != 0, (fmt, opt, bad_kind)

    def cli(command, raw):
        return subprocess.check_output(command.split(), input=raw)

    def zstd(raw):
        return cli(f"zstd -qc --stream-size={len(raw)}", raw)

    def alone(raw):
        return lzma.compress(raw, format=lzma.FORMAT_ALONE)

    filters = [
        (gzip.compress, gzip.decompress, "gzip"),
        (bz2.compress, bz2.decompress, "bzip2"),
        (lzma.compress, lzma.decompress, "xz"),
        (zstd, lambda x: cli("zstd -dc", x), "zstd"),
        (alone, lzma.decompress, "xz --format=lzma"),
    ]
    noisy = random.Random(11).randbytes(315000)
    for mode, (encode, decode, command) in enumerate(filters, 1):
        args = [exe, "filter", str(mode)]
        if mode != 5:
            assert visit("tar", encode(tar_bytes(items)), True) == expected
        short_repeat = b"abcdef" * 50000
        long_repeat = noisy[:800] * 400
        for plain in (b"", b"A", short_repeat, noisy, long_repeat):
            compressed = subprocess.check_output(args, input=plain)
            assert decode(compressed) == cli(command + " -dc", compressed) == plain
            # The fixed-code DEFLATE encoder resets history at each
            # short read, so only require savings within that distance.
            if plain == short_repeat or (mode != 1 and plain == long_repeat):
                assert len(compressed) < len(plain) // 2
            ref = encode(plain)
            external = cli(command + " -c" if mode != 4 else "zstd -qc --long=20", plain)
            for sample in (compressed, ref, external):
                assert subprocess.check_output([*args, str(len(plain))], input=sample) == plain
            for bad, limit in ((compressed[:-1], len(plain)), (compressed, len(plain) - 1)):
                if limit >= 0:
                    run = subprocess.run([*args, str(limit)], input=bad, capture_output=True)
                    assert run.returncode == 1 and len(run.stdout) <= limit
        if mode != 5:
            damaged = bytearray(compressed)
            damaged[-9 if mode in (2, 3) else -1] ^= 4
            assert subprocess.run([*args, "500000"], input=damaged, capture_output=True).returncode == 1
        if mode != 1:
            distant = noisy[:32768] * 2
            raw = encode(distant)
            constrained = [*args, str(len(distant)), "4096"]
            assert subprocess.run(constrained, input=raw, capture_output=True).returncode == 1
            constrained[-1] = "2621440" if mode == 2 else "65536"
            assert subprocess.check_output(constrained, input=raw) == distant
    for level in range(1, 10):
        raw = bz2.compress(noisy[:1000], compresslevel=level)
        assert subprocess.check_output([exe, "filter", "2", "1000"], input=raw) == noisy[:1000]
    skip = struct.pack("<II", 0x184D2A5E, 3) + b"abc"
    frames = skip + zstd(b"first") + skip + zstd(b"last")
    assert subprocess.check_output([exe, "filter", "4", "9"], input=frames) == b"firstlast"
    crc32 = cli("xz --check=crc32 --block-size=32KiB -c", noisy)
    assert subprocess.check_output([exe, "filter", "3", str(len(noisy))], input=crc32) == noisy
    print("gzip, bzip2, XZ, Zstandard, LZMA: CLI/Python, blocks, checksums and output limits: OK")

    for method in (0, 8, 12, 14, 93):
        if method != 93:
            buf = io.BytesIO()
            with zipfile.ZipFile(buf, "w", compression=method) as z:
                z.writestr("data", big_data)
            assert visit("zip", buf.getvalue(), True) == f"data {len(big_data)} 0\n".encode() + big_data
        else:
            # Python < 3.14 lacks method 93. Replace a STORE payload and
            # directory offsets with a reference frame, and vice versa.
            packed = zstd(big_data)
            buf = io.BytesIO()
            with zipfile.ZipFile(buf, "w") as z:
                z.writestr("data", big_data)
            raw = bytearray(buf.getvalue().replace(big_data, packed))
            cd = 34 + len(packed)
            for start in (0, cd + 2):
                struct.pack_into("<H", raw, start + 8, 93)
                struct.pack_into("<I", raw, start + 18, len(packed))
            struct.pack_into("<I", raw, len(raw) - 6, cd)
            assert visit("zip", raw, True).endswith(big_data)
            with zipfile.ZipFile(Path(tmp) / "created-zip-93") as z:
                info = z.getinfo("sub/data")
                z.fp.seek(info.header_offset + 30 + len(info.filename))
                assert cli("zstd -dc", z.fp.read(info.compress_size)) == big_data

        path = Path(tmp) / f"aes-{method}.zip"
        subprocess.run([exe, "write", "zip", path, str(method), "good", "test"], check=True)
        raw = path.read_bytes()
        assert visit("zip", raw, True, entries=4, password="test") == want_out
        visit("zip", raw, entries=4, error=2)
        visit("zip", raw, entries=4, password="wrong", error=3)
        with zipfile.ZipFile(path) as z:
            info = z.getinfo("sub/data")
            assert info.compress_type == 99 and info.CRC == 0
            start = info.header_offset + 30 + len(info.filename) + len(info.extra) + 18
            damaged = bytearray(raw)
            damaged[start] ^= 1
            visit("zip", damaged, entries=4, password="test", error=4)
        if method != 93 and shutil.which("7z"):
            assert subprocess.check_output(["7z", "x", "-so", "-ptest", path, "sub/data"]) == big_data

    fixture = Path(tmp) / "sample.txt"
    fixture.write_bytes(big_data)
    for command, name in ((["zip", "-q", "-P", "test"], "classic.zip"),
                          (["7z", "a", "-tzip", "-mem=AES256", "-ptest"], "winzip.zip")):
        if not shutil.which(command[0]):
            continue
        subprocess.run([*command, name, fixture.name], cwd=tmp, check=True, stdout=subprocess.DEVNULL)
        raw = (Path(tmp) / name).read_bytes()
        assert visit("zip", raw, True, password="test").endswith(big_data)
        visit("zip", raw, error=2)
    print("ZIP 0/8/12/14/93, WinZip AES-256, authentication, ZipCrypto and TAR variants: OK")
