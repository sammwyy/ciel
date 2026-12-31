#!/usr/bin/env python3
"""Build tiny deterministic PE32 programs without a Windows toolchain."""

import struct
import sys
from pathlib import Path

BASE = 0x400000
TEXT, DATA, RELOC = 0x1000, 0x2000, 0x3000
IAT = DATA + 0x60


def generate(name):
    text = bytearray()
    data = bytearray(512)
    reloc = bytearray()
    fixes = {TEXT: [], DATA: []}
    directories = {}

    def absolute(op, rva):
        text.extend(bytes.fromhex(op))
        fixes[TEXT].append(len(text))
        text.extend(struct.pack("<I", BASE + rva))

    def call(index):
        absolute("ff15", IAT + index * 4)

    def string(offset, value):
        data[offset:offset + len(value) + 1] = value + b"\0"
        return DATA + offset

    def imports(dll, *names):
        directories[1] = DATA, 40
        struct.pack_into("<5I", data, 0, DATA + 0x40, 0, 0, string(0x28, dll), IAT)
        for i, symbol in enumerate(names):
            if isinstance(symbol, int):
                value = 0x80000000 | symbol
            else:
                value = string(0x80 + 32*i, b"\0\0" + symbol)
            for table in (0x40, 0x60):
                struct.pack_into("<I", data, table + 4*i, value)

    if name in ("hello.exe", "fixed.exe", "missing.exe"):
        imports(b"KERNEL32.dll", b"GetStdHandle", b"WriteFile", b"ExitProcess",
                b"Sleep" if name != "missing.exe" else b"NotImplemented")
        message = b"PE32 native: TEB OK\n"
        # Sleep across a dispatch, then check FS:[18h] and the TEB self pointer.
        text.extend(bytes.fromhex("6a01"))
        call(3)
        text.extend(bytes.fromhex("64a118000000 85c0 7405 394018 7403 31c0 c3"))
        text.extend(bytes.fromhex("6af5"))  # STD_OUTPUT_HANDLE
        call(0)
        text.extend(bytes.fromhex("6a00 6a00"))
        absolute("68", DATA + 0x300)  # bytes written, in the zero-filled tail
        text.extend((0x6a, len(message)))
        absolute("68", string(0x120, message))
        text.append(0x50)
        call(1)
        text.extend(bytes.fromhex("6a2a"))
        call(2)
    elif name == "crt.exe":
        imports(b"MsVcRt.DLL", b"malloc", b"puts", b"free")
        fixes[DATA].append(0x110)
        struct.pack_into("<I", data, 0x110, BASE + string(0x120, b"PE32 CRT: relocated"))
        text.extend(bytes.fromhex("6a20"))
        call(0)
        # Keep malloc's result on the stack as the argument to free.
        text.extend(bytes.fromhex("83c404 85c0 7501 c3 50"))
        absolute("ff35", DATA + 0x110)
        call(1)
        text.extend(bytes.fromhex("83c404"))
        call(2)
        text.extend(bytes.fromhex("83c404 b807000000 c3"))
    elif name == "dialog.exe":
        imports(b"USER32.dll", b"MessageBoxA")
        text.extend(bytes.fromhex("6a00"))
        absolute("68", string(0x100, b"PE32 dialog"))
        absolute("68", string(0x120, b"Native Ciel window"))
        text.extend(bytes.fromhex("6a00"))
        call(0)
        text.append(0xc3)
    elif name == "exports.exe":
        imports(b"Sample.dll", b"answer", 7)
        call(0)
        text.append(0x50)
        call(1)
        text.extend(bytes.fromhex("59 01c8 c3"))
    elif name == "sample.dll":
        directories[0] = DATA, 0x80
        struct.pack_into("<10I", data, 0, 0, 0, 0, string(0x50, b"sample.dll"),
                         7, 1, 1, DATA + 0x30, DATA + 0x34, DATA + 0x38)
        struct.pack_into("<IIH", data, 0x30, TEXT + 8, string(0x60, b"answer"), 0)
        text.extend(bytes.fromhex("b801000000 c20c00"))  # DllMain: TRUE
        absolute("a1", DATA + 0x100)
        text.append(0xc3)
        struct.pack_into("<I", data, 0x100, 21)
    else:
        raise ValueError(name)

    for page, offsets in fixes.items():
        if not offsets:
            continue
        entries = [0x3000 | off for off in offsets]
        if len(entries) % 2:
            entries.append(0)
        reloc.extend(struct.pack("<II" + "H"*len(entries), page, 8 + 2*len(entries), *entries))
    if name != "fixed.exe":
        directories[5] = RELOC, len(reloc)

    header = bytearray(512)
    header[:2] = b"MZ"
    struct.pack_into("<I", header, 60, 0x80)
    flags = 0x102 | (0x2000 if name.endswith(".dll") else 0)
    struct.pack_into("<4sHHIIIHH", header, 0x80, b"PE\0\0", 0x14c, 3, 0, 0, 0, 224, flags)
    opt = 0x98
    struct.pack_into("<HBB9I", header, opt, 0x10b, 0, 0, 512, 1024, 0, TEXT, TEXT,
                     DATA, BASE, 4096, 512)
    struct.pack_into("<HHHHHH", header, opt + 40, 4, 0, 0, 0, 4, 0)
    struct.pack_into("<IIIHH6I", header, opt + 56, 0x4000, 512, 0, 3, 0x40,
                     262144, 4096, 65536, 4096, 0, 16)
    for index, pair in directories.items():
        struct.pack_into("<II", header, opt + 96 + 8*index, *pair)
    sections = [(b".text", text, 0x60000020), (b".data", data, 0xc0000040),
                (b".reloc", reloc, 0x42000040)]
    for i, (label, content, attr) in enumerate(sections):
        assert len(content) <= 512
        struct.pack_into("<8sIIII12xI", header, opt + 224 + 40*i, label,
                         1024 if i == 1 else len(content), 4096*(i+1), 512, 512*(i+1), attr)
    return header + b"".join(s.ljust(512, b"\0") for _, s, _ in sections)


if __name__ == "__main__":
    path = Path(sys.argv[1])
    path.write_bytes(generate(path.name))
