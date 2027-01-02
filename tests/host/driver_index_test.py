"""Build the largest boot directory, including a dependency past bit 31."""
from pathlib import Path
import struct
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from drivers import index


def rejects(specs):
    try:
        index(specs)
    except ValueError:
        return
    raise AssertionError("accepted invalid driver directory")


with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp) / "system/drivers"
    root.mkdir(parents=True)
    paths = [root / f"{i:03}.ko" for i in range(129)]
    for path in paths:
        path.write_bytes(b"module")
    specs = []
    for i, path in enumerate(paths[:128]):
        aliases = ",".join(f"1234:{i*32+j:04x}" for j in range(32))
        specs.append(f"{aliases}={path}" + (",126.ko" if i == 127 else ""))
    data = index(specs)
    assert data == index(reversed(specs))
    assert struct.unpack_from("<4sHHHH", data) == (b"CDI2", 128, 4096, 1, 0)
    assert len(data) == 12 + 128 * 104 + 4096 * 4 + 2
    assert struct.unpack_from("<H", data, len(data)-2) == (126,)
    rejects(specs + [f"1234:1234={paths[-1]}"])
    rejects(["0001:0001," + specs[0], *specs[1:]])
    rejects([f"1234:0000={paths[0]},001.ko", f"1234:0001={paths[1]},000.ko"])
    rejects([f"1234:0000={paths[0]},missing.ko"])
    rejects([f"ffff:0001={paths[0]}"])
    for alias in ("class:0101", "1234:5678@100", "usb:unknown", "ffff:0001@01"):
        rejects([f"{alias}={paths[0]}"])
    assert index([f"class:0c0310={paths[0]}"])[-8:] == bytes.fromhex("ffff1001030c0000")
    assert index([f"8086:1229@08={paths[0]}"])[-8:] == bytes.fromhex("ffff080286802912")
    rejects(["8086:1229@08," + specs[0], *specs[1:]])
    assert index([f"acpi:battery={paths[0]}"])[-4:] == bytes.fromhex("ffff0100")
    assert index([f"ps2:synaptics={paths[0]}"])[-4:] == bytes.fromhex("ffff0900")
    assert index([f"usb:network={paths[0]}"])[-4:] == bytes.fromhex("ffff0a00")
    assert index([f"ps2:alps={paths[0]}"])[-4:] == bytes.fromhex("ffff0c00")
    assert index([f"usb:audio={paths[0]}"])[-4:] == bytes.fromhex("ffff0d00")
    assert index([f"1000:0001,1000:0001={paths[0]}"]) == index([f"1000:0001={paths[0]}"])
    vid = root / "video"
    vid.mkdir()
    svga, vbva = vid / "svga.ko", vid / "vbva.ko"
    svga.write_bytes(b"svga")
    vbva.write_bytes(b"vbva")
    order = index([f"80ee:beef={vbva}", f"15ad:0405,80ee:beef={svga}"])
    assert order.find(b"video/svga.ko") < order.find(b"video/vbva.ko")
    print("Driver directory limits, deterministic output, dependencies and aliases: OK")
