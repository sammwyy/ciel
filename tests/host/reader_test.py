"""Exercise the public document APIs without any desktop dependencies."""
import base64
from pathlib import Path
import subprocess
import tempfile
import zipfile
import zlib


def packed(value):
    data = base64.a85encode(zlib.compress(value)) + b"~>"
    return (b"<</Filter [/ASCII85Decode /FlateDecode]/Length %d>>\nstream\n" % len(data)
            + data + b"\nendstream")


def pdf(*objects):
    result = b"%PDF-1.6\n"
    for i, obj in enumerate(objects, 1):
        result += b"%d 0 obj\n" % i + obj + b"\nendobj\n"
    return result + b"%%EOF"


with tempfile.TemporaryDirectory() as tmp:
    folder = Path(tmp)
    exe = folder / "read"
    subprocess.run(["make", "-s", "-f", "tests/host/archive.mk"], check=True)
    subprocess.run(["cc", "-Wall", "-Wextra", "-Werror", "-O1", "-Wl,--gc-sections",
                    "-Ilibraries/liboffice/include", "-Ilibraries/libpdf/include",
                    "-Ilibraries/libdeflate/include", "-Ilibraries/libxml/include",
                    "-Ilibraries/archive/include", "-idirafter", "libraries/libc/include",
                    "libraries/libpdf/objects.c", "libraries/libpdf/render.c",
                    "libraries/liboffice/office.c", "libraries/liboffice/pictures.c",
                    "libraries/libxml/xml.c", "libraries/libc/text.c",
                    "-x", "c", "-", "-x", "none", "build/tests/archive/formats.a", "-o", exe],
                   input=br"""
#include <fcntl.h>
#include <office.h>
#include <pdf.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
static int item(void *ctx, const pdf_item_t *v) {
    if (v->type == PDF_TEXT) printf("%d:%.*s\n", v->x, (int)v->bytes, (const char *)v->data);
    if (v->type == PDF_RGB) printf("rgb %u %u\n", v->image_width, v->image_height);
    return ctx != NULL;
}
static int text(void *ctx, unsigned type, office_style_t s, const char *data, unsigned n) {
    if (type == OFFICE_TEXT) printf("%d:%x:%.*s\n", s.flags, s.color, (int)n, data);
    if (type == OFFICE_PAGE) puts("page");
    return ctx != NULL;
}
static int picture(void *ctx, const char *id, const void *data, unsigned n) {
    printf("image %s\n", id);
    return ctx || n < 8 || *(const unsigned char *)data != 137;
}
int main(int argc, char **argv) {
    int fd = open(argv[1], O_RDONLY);
    if (argc > 2) {
        int format = office_read(fd, text, NULL);
        if (format < 1 || office_pictures(fd, picture, NULL)) return 1;
        printf("format %d\n", format);
        return office_read(fd, text, argv) >= 0;
    }
    unsigned n = lseek(fd, 0, SEEK_END);
    char *buf = malloc(n);
    if (pread(fd, buf, n, 0) != (ssize_t)n) return 2;
    pdf_t *doc = NULL;
    int rc = pdf_open(&doc, buf, n);
    unsigned w, h;
    for (unsigned i = 0; i < pdf_pages(doc) && !rc; i++) {
        rc = pdf_render(doc, i, &w, &h, item, NULL);
        printf("page %u %u\n", w, h);
    }
    pdf_close(doc);
    free(buf);
    return rc != 0;
}
""", check=True)

    def run(path, valid=True):
        args = [] if path.suffix == ".pdf" else ["office"]
        proc = subprocess.run([exe, path, *args], capture_output=True, timeout=5)
        assert proc.returncode == (0 if valid else 1), (path, proc)
        return proc.stdout.decode()

    path = folder / "read.pdf"
    subprocess.run(["python3", "tools/gen_sample_pdf.py", path], check=True)
    guide = run(path)
    assert guide.count("page 520 688") == 2 and "rgb 448 146" in guide and "The lighthouse" in guide
    root = b"<</Type/Catalog /Pages 2 0 R>>"
    tree = b"<</Type/Pages /Kids[3 0 R] /MediaBox[0 0 400 600]>>"
    leaf = b"<</Type/Page/Parent 2 0 R/Resources<</Font<</F 6 0 R>>>>/Contents[4 0 R 5 0 R]>>"
    streams = [packed(b"BT /F 12 Tf 42 520 Td [<0102> 5 <0304>] TJ ET"),
               packed(b"BT /F 12 Tf 46 400 Td (\\101\\(\\)) Tj ET")]
    font = b"<</Type/Font/BaseFont/Example/ToUnicode 7 0 R>>"
    cmap = packed(b"1 beginbfrange <01> <03> <0061> endbfrange 1 beginbfchar <04> <00E9> endbfchar")
    path.write_bytes(pdf(root, tree, leaf, *streams, font, cmap))
    assert run(path) == "42:abc\u00e9\n46:A()\npage 400 600\n"
    for broken in [pdf(root, tree, leaf, *streams, font, cmap, b"<</Encrypt 9 0 R>>"),
                   pdf(root, b"<</Type/Pages/Kids[2 0 R]>>"),
                   pdf(root, tree, leaf, b"<</Length 20000>>\nstream\nshort"),
                   pdf(root, tree, leaf, packed(b" " * 530000))]:
        path.write_bytes(broken)
        run(path, False)
    for ext in ("docx", "odt"):
        path = folder / ("sample." + ext)
        subprocess.run(["python3", "tests/media/office.py", path], check=True)
        content = run(path)
        if ext == "docx":
            assert "1:206090:Harbor & caf\u00e9" in content and "page\n0:202433:Island" in content
            assert "image rId2" in content and "image rId1" not in content and "format 1" in content
        else:
            assert "Coastal sunset" in content and "image Pictures/sample.png" in content and "format 2" in content
        path.write_bytes(path.read_bytes()[:-8])
        run(path, False)
    for xml in ["<document><p>bad</document>", "<!DOCTYPE document><document/>"]:
        with zipfile.ZipFile(path, "w") as z:
            z.writestr("word/document.xml", xml)
        run(path, False)
    print("Document readers: PDF pages, images, ToUnicode, DOCX/ODT styles, relationships and errors: OK")
