"""Small deterministic archives with a payload larger than the decode window."""
import gzip
import io
from pathlib import Path
import sys
import tarfile
import zipfile

target = Path(sys.argv[1])
payload = bytes(range(256)) * 257
if target.suffix == ".zip":
    with zipfile.ZipFile(target, "w") as archive:
        for name, data in [("dir/", b""), ("dir/tiny", b"abc"), ("data", payload)]:
            info = zipfile.ZipInfo(name)
            archive.writestr(info, data, zipfile.ZIP_DEFLATED if name == "data" else zipfile.ZIP_STORED)
else:
    stream = io.BytesIO()
    with tarfile.open(mode="w", fileobj=stream, format=tarfile.USTAR_FORMAT) as archive:
        for name, data in [("dir/", b""), ("dir/tiny", b"abc"), ("data", payload)]:
            info = tarfile.TarInfo(name)
            if name.endswith("/"):
                info.type = tarfile.DIRTYPE
            info.size = len(data)
            archive.addfile(info, io.BytesIO(data))
    target.write_bytes(gzip.compress(stream.getvalue(), mtime=0))
