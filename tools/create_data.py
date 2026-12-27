#!/usr/bin/env python3
"""Create a new regular file only; never format an existing path or device."""
import argparse
import getpass
import hashlib
import os
from pathlib import Path
import re
import secrets
import struct
import subprocess
import tempfile
import uuid
import warnings


GROUPS = {"admins": 100, "users": 101}


def prompt(name):
    with warnings.catch_warnings():
        warnings.simplefilter("error", getpass.GetPassWarning)
        password = getpass.getpass(f"Password for {name}: ")
        if password != getpass.getpass("Confirm password: "):
            raise ValueError("passwords do not match")
        return password


def provision(root, users, ask, disabled):
    if len(users) > 32:
        raise ValueError("at most 32 accounts")
    names = set()
    profiles, auth = bytearray(), bytearray()
    for uid, spec in enumerate(users, 1000):
        name, group, display = (spec.split(":", 2) + ["", ""])[:3]
        group = group or "users"
        display = display or name
        if not re.fullmatch("[a-z][a-z0-9_-]{0,30}", name) or name in names:
            raise ValueError("invalid or duplicate username")
        if group not in GROUPS or not re.fullmatch("[ -~]{1,47}", display):
            raise ValueError("expected group admins/users and a printable ASCII display name")
        names.add(name)
        salt = secrets.token_bytes(16)
        if name in disabled:
            verifier = secrets.token_bytes(32)
        else:
            password = ask(name)
            if not re.fullmatch("[ -~]{15,127}", password):
                raise ValueError("use 15 to 127 printable US keyboard characters")
            verifier = hashlib.pbkdf2_hmac("sha256", password.encode("ascii"), salt, 600_000)
            del password
        profiles.extend(struct.pack("<II32s48sI", uid, GROUPS[group], name.encode(),
                                    display.encode(), int(name in disabled)))
        auth.extend(struct.pack("<I16s32s", uid, salt, verifier))
    if not set(disabled) < names:
        raise ValueError("unknown disabled account or no enabled account")
    (root / ".ciel-accounts").write_bytes(profiles)
    (root / ".ciel-auth").write_bytes(auth)
    (root / ".ciel-auth").chmod(0o600)
    return names


def create(path, mib=32, users=(), ask=prompt, disabled=()):
    identity = uuid.uuid4()
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        (root / ".ciel-data").write_bytes(b"CIEL-DATA-2\n" if users else b"CIEL-DATA-1\n")
        for name in ("config", "data", "apps"):
            (root / name).mkdir()
        if users:
            (root / "shared").mkdir()
        for username in sorted(provision(root, users, ask, disabled) if users else ["sammy"]):
            home = root / "users" / username
            home.mkdir(mode=0o700, parents=True)
            for name in ("desktop", "documents", "downloads", "pictures", "music",
                         "videos", ".apps", ".bin", ".config", ".data", ".cache"):
                (home / name).mkdir()
        with os.fdopen(os.open(path, os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o600), "wb") as image:
            image.truncate(mib << 20)
        subprocess.run(["mkfs.ext2", "-q", "-b", "1024", "-O", "none,filetype,large_file",
                        "-U", str(identity), "-L", "CielData", "-d", root, path.resolve()],
                       check=True)
    return identity


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("--mib", type=int, default=32)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--user", action="append", metavar="NAME[:GROUP[:DISPLAY]]",
                      help="add an account; repeat to add more (groups: users, admins)")
    mode.add_argument("--live", action="store_true", help="unauthenticated sammy development profile")
    parser.add_argument("--disable", action="append", default=[], metavar="NAME",
                        help="reserve a disabled account with no usable password")
    args = parser.parse_args()
    if args.live and args.disable:
        parser.error("--disable requires --user")
    try:
        print(create(args.image, args.mib, args.user, disabled=args.disable))
    except (ValueError, getpass.GetPassWarning, EOFError) as exc:
        parser.error(str(exc) or "password input cancelled")
