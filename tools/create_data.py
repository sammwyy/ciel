#!/usr/bin/env python3
"""Create a new regular file only; never format an existing path or device."""
import argparse
from pathlib import Path
import subprocess
import tempfile
import uuid


def create(path, mib=32):
    identity = uuid.uuid4()
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        (root / ".ciel-data").write_bytes(b"CIEL-DATA-1\n")
        for name in ("config", "data", "apps"):
            (root / name).mkdir()
        home = root / "users" / "sammy"
        home.mkdir(parents=True)
        for name in ("desktop", "documents", "downloads", "pictures", "music",
                     "videos", ".apps", ".bin", ".config", ".data", ".cache"):
            (home / name).mkdir()
        with path.open("xb") as image:
            image.truncate(mib << 20)
        subprocess.run(["mkfs.ext2", "-q", "-b", "1024", "-O", "none,filetype,large_file",
                        "-U", str(identity), "-L", "CielData", "-d", root, path.resolve()],
                       check=True)
    return identity


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("--mib", type=int, default=32)
    args = parser.parse_args()
    print(create(args.image, args.mib))
