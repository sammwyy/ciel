"""Cross-check Ciel's archive readers against Python writers and damaged input."""
import gzip
import io
from pathlib import Path
import stat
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
    subprocess.run(["cc", "-Wall", "-Werror", "-Os", "-Ilibraries/archive/include",
                    "-Isdk/include/uapi", "-Ilibraries/libdeflate/include",
                    "libraries/libdeflate/deflate.c", "libraries/archive/reader.c",
                    "libraries/archive/zip.c", "libraries/archive/zip_write.c",
                    "libraries/archive/tar.c", "libraries/archive/tar_write.c", "-x", "c", "-",
                    "-o", exe], check=True, input=b"""
#include <fcntl.h>
#include <tar.h>
#include <zip.h>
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
        ciel_archive_source_t src = {&s, src_next, src_read};
        int rc = (mode[0] == 'z' ? ciel_zip_write : ciel_tar_write)(fd, opt, src);
        close(fd);
        return !!rc;
    }
    ciel_archive_sink_t sink = {argc > 4 ? argv : NULL, entry, data};
    return !!(argv[1][0] == 'z' ? ciel_zip_read : ciel_tar_read)
        (0, atoi(argv[2]), atoi(argv[3]), sink);
}
""")

    def visit(fmt, raw, ok=False, entries=3, limit=200000, abort=False):
        path = Path(tmp) / "sample"
        path.write_bytes(raw)
        with path.open("rb") as fp:
            result = subprocess.run([exe, fmt, str(entries), str(limit)] + (["abort"] if abort else []),
                                    stdin=fp, stdout=subprocess.PIPE)
            assert fp.tell() == 0
        assert result.returncode == (0 if ok else 1), (fmt, len(raw), result.returncode)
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
    for fmt, opt in (("zip", 0), ("zip", 1), ("tar", 0), ("tar", 1)):
        out = Path(tmp) / f"created-{fmt}-{opt}"
        subprocess.run([exe, "write", fmt, out, str(opt)], check=True)
        raw = out.read_bytes()
        assert visit(fmt, raw, True, entries=4, limit=len(big_data) + 4) == want_out
        if fmt == "zip":
            with zipfile.ZipFile(io.BytesIO(raw), "r") as z:
                assert z.testzip() is None
                names = z.namelist()
                assert names == ["dir/", "dir/empty", long_name, "sub/data"]
                assert z.read("dir/empty") == b""
                assert z.read(long_name) == b"tiny"
                assert z.read("sub/data") == big_data
        else:
            mode = "r:gz" if opt else "r:"
            with tarfile.open(fileobj=io.BytesIO(raw), mode=mode) as t:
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

    print("ZIP and TAR read/write, data descriptors, ustar, gzip, paths, checksums and quotas: OK")
