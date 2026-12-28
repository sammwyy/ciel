"""Exercise upstream TinyXML-2's own command-line executable, not a wrapper."""
from source_port import source_port


def compile_xml(root, tests, cc):
    cc("-Os", root / "tinyxml2.cpp", root / "xmltest.cpp", "-o", tests / "xmltest.elf")
    (tests / "good.xml").write_text("<root>" + "<node key='value'>a&amp;b</node>" * 500 + "</root>")
    (tests / "bad.xml").write_text("<root><child></root>")


if __name__ == "__main__":
    digest = "3bdf15128ba16686e69bce256cc468e76c7b94ff2c7f391cc5ec09e40bff3839"
    with source_port("tinyxml2-10.0.0", digest, compile_xml, cxx=True) as vm:
        # Upstream exits zero even when parsing fails. Verify the parser status too.
        for name, error in (("good", 0), ("bad", 14)):
            log = vm.run_program("xmltest", args=f"/tests/{name}.xml")
            assert f"ErrorID={error}\n" in log, log
        print("8 MiB Pentium: unmodified TinyXML-2 xmltest accepts and rejects XML: OK")
