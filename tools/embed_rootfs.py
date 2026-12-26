"""Embed the editable text files used by fs_init in both kernel and host builds."""

import json
from pathlib import Path
import sys

for path in map(Path, sys.argv[1:]):
    text = json.dumps(path.read_text(encoding="utf-8"), ensure_ascii=False)
    text = text.replace("@HOME@", '" CIEL_DEFAULT_HOME "')
    print(f"static const char {path.stem.lower()}_txt[] = {text};")
