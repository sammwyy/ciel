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
                    "libraries/archive/zip.c", "libraries/archive/tar.c", "-x", "c", "-",
                    "-o", exe], check=True, input=b"""
#include <tar.h>
#include <zip.h>
#include <stdio.h>
#include <stdlib.h>
static int entry(void *ctx, const char *path, unsigned size, int dir) {
    return printf("%s %u %d\\n", path, size, dir) < 0;
}
static int data(void *ctx, const void *p, unsigned n) {
    return ctx || fwrite(p, 1, n, stdout) != n;
}
int main(int argc, char **argv) {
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
    print("ZIP, data descriptors, ustar, gzip, paths, checksums and quotas: OK")
