"""Create clangd's compilation database from a dry run of the Ciel build."""

import json
import os
from pathlib import Path
import shlex
import subprocess
import sys


def commands():
    # A serial dry run prints one command per line, including all target-specific
    # flags. No object has to be out of date to get its command.
    output = subprocess.check_output(
        [*sys.argv[1:], "--no-print-directory", "-Bn", "-j1"],
        env={**os.environ, "MAKEFLAGS": ""}, text=True)
    entries = {}
    for line in output.splitlines():
        if " -o " not in line or ".c " not in line:
            continue
        args = shlex.split(line)
        sources = [arg for arg in args if arg.endswith(".c")]
        flags = [arg for arg in args[:args.index("-o")]
                 if arg not in sources and arg != "-c"]
        # Host tests compile several sources at once. Prefer the target
        # command for files that are also compiled into the kernel.
        for source in sources:
            entries.setdefault(source, {
                "directory": str(Path.cwd()),
                "file": source,
                "arguments": [*flags, "-c", source],
            })
    return list(entries.values())


if __name__ == "__main__":
    print(json.dumps(commands(), indent=2))
