"""Compare clean kernel and ISO builds without touching existing artifacts."""
from hashlib import sha256
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import time


def build(make, parent, name, headers, prefix, env=None):
    with TemporaryDirectory(dir=parent, prefix=prefix) as tmp:
        # xorriso inherits /boot permissions from the staging directory.
        # Let make create it normally inside the private temporary parent.
        root = parent / Path(tmp).name / "out"
        outputs = [root / (name + ext) for ext in (".elf", ".iso")]
        # Preserve GNU make's jobserver descriptors for the recursive build.
        subprocess.run([make, "--no-print-directory", f"BUILD={root}",
                        f"DEBUG_HEADERS={headers}", outputs[1]], env=env,
                       stdout=subprocess.DEVNULL, close_fds=False, check=True)
        return {p.name: sha256(p.read_bytes()).hexdigest() for p in outputs}


if __name__ == "__main__":
    make, directory, name, headers = sys.argv[1:]
    parent = Path(directory)
    parent.mkdir(parents=True, exist_ok=True)
    first = build(make, parent, name, headers, "first-")
    time.sleep(2)
    second = build(make, parent, name, headers, "second-", dict(os.environ, LC_ALL="C"))
    for file, digest in first.items():
        print(f"{file} sha256 {digest}" + (f" / {second[file]}" if digest != second[file] else ""))
    if first != second:
        sys.exit("NOT reproducible: clean builds differ")
    print("reproducible: two clean builds produced an identical kernel and ISO")
