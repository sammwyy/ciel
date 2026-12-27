"""Pack the pinned Mozilla CA file with subject offsets, not native pointers."""
import base64
import hashlib
from pathlib import Path
import re
import sys


def tlv(data, pos):
    n = data[pos + 1]
    start = pos + 2
    if n >= 128:
        width = n - 128
        assert 1 <= width <= 3
        n = int.from_bytes(data[start:start + width], "big")
        start += width
    assert start + n <= len(data)
    return start, start + n


def subject(data):
    tbs, _ = tlv(data, 0)
    pos, _ = tlv(data, tbs)
    if data[pos] == 0xa0:  # optional version
        _, pos = tlv(data, pos)
    for _ in range(4):  # serial, signature, issuer, validity
        _, pos = tlv(data, pos)
    _, end = tlv(data, pos)
    return pos, end - pos


source = Path(sys.argv[1]).read_bytes()
if hashlib.sha256(source).hexdigest() != "e356a5219f234da64b8589947e3a6f1ed9fc0906358c8d354d804bf3c0ff2f12":
    sys.exit("CA bundle checksum changed; verify the upstream release before updating")
roots = bytearray()
print("static const struct { unsigned start, size, name, length; } roots[] = {")
for pem in re.findall(rb"-----BEGIN CERTIFICATE-----(.*?)-----END CERTIFICATE-----", source, re.S):
    der = base64.b64decode(pem)
    name, length = subject(der)
    print(f"    {{{len(roots)}, {len(der)}, {len(roots)+name}, {length}}},")
    roots.extend(der)
print("};\nstatic const unsigned char root_bytes[] = {")
for start in range(0, len(roots), 32):
    print(",".join(map(str, roots[start:start+32])) + ",")
print("};")
