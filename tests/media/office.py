"""Small deterministic Office packages, with the relationship table last."""
from pathlib import Path
import sys
import zipfile


def fixture(path):
    with zipfile.ZipFile(path, "w") as z:
        def put(name, data, method=zipfile.ZIP_DEFLATED):
            z.writestr(zipfile.ZipInfo(name), data, method)

        image = Path("tests/media/dot.png").read_bytes()
        if path.suffix == ".docx":
            put("word/media/sample.png", image)
            put("word/document.xml", """<w:document xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main"
                xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main"
                xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships">
                <w:body><w:p><w:r><w:rPr><w:b/><w:color w:val="206090"/></w:rPr>
                <w:t>Harbor &amp; caf&#233;</w:t></w:r></w:p>
                <w:p><w:r><w:drawing><a:blip r:embed="rId2"/></w:drawing></w:r></w:p>
                <w:p><w:r><w:br w:type="page"/><w:t>Island crossing</w:t></w:r></w:p>
                </w:body></w:document>""")
            put("word/_rels/document.xml.rels", """<Relationships
                xmlns="http://schemas.openxmlformats.org/package/2006/relationships">
                <Relationship Id="rId1" Target="media/sample.png" TargetMode="External"/>
                <Relationship Id="rId2" Target="media/sample.png"/></Relationships>""")
        else:
            put("mimetype", "application/vnd.oasis.opendocument.text", zipfile.ZIP_STORED)
            put("content.xml", """<office:document-content
                xmlns:office="urn:oasis:names:tc:opendocument:xmlns:office:1.0"
                xmlns:text="urn:oasis:names:tc:opendocument:xmlns:text:1.0"
                xmlns:draw="urn:oasis:names:tc:opendocument:xmlns:drawing:1.0"
                xmlns:xlink="http://www.w3.org/1999/xlink">
                <office:body><office:text><text:h>Coastal sunset</text:h>
                <text:p><draw:image xlink:href="Pictures/sample.png"/></text:p>
                </office:text></office:body></office:document-content>""")
            put("Pictures/sample.png", image)


if __name__ == "__main__":
    fixture(Path(sys.argv[1]))
