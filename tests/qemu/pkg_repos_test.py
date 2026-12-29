"""Two independently signed static catalogs, including overlapping package IDs."""
from functools import partial
from hashlib import sha256
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from io import BytesIO
from pathlib import Path
import sys
import tarfile
import tempfile
import threading

from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
from cryptography.hazmat.primitives.serialization import Encoding, PublicFormat

from qemu_test import Ciel


class Handler(SimpleHTTPRequestHandler):
    def do_GET(self):
        self.server.requests.append(self.path)
        super().do_GET()


def publish(root, repo, key, packages):
    base = root / repo / "v1/x86"
    (base / "packages").mkdir(parents=True, exist_ok=True)
    body = b"ciel-1\tx86\n"
    for name, version, deps in sorted(packages):
        data = BytesIO()
        message = f"{repo} {name} {version}".encode()
        with tarfile.open(fileobj=data, mode="w:gz", format=tarfile.USTAR_FORMAT) as archive:
            for path, content in [("package.json", b"{}"), ("payload/message", message)]:
                member = tarfile.TarInfo(path)
                member.size = len(content)
                archive.addfile(member, BytesIO(content))
        blob = data.getvalue()
        digest = sha256(blob).hexdigest()
        (base / "packages" / (digest + ".cpkg")).write_bytes(blob)
        body += (f"{name}\t{version}\t1\tdata\ttools\t1.0\t-\t{deps}\t"
                 f"{len(blob)}\t{digest}\tFrom {repo}\n").encode()
    signature = key.sign(sha256(body).digest()).hex().encode()
    (base / "index.idx").write_bytes(signature + b"\n" + body)
    return key.public_key().public_bytes(Encoding.Raw, PublicFormat.Raw).hex()


def run(iso, root):
    main, extra = Ed25519PrivateKey.generate(), Ed25519PrivateKey.generate()
    primary = publish(root, "main", main,
                      [("common", "3", "-"), ("helper", "2", "-"), ("shared", "1", "-")])
    secondary = publish(root, "extra", extra, [("common", "1", "helper,shared"), ("helper", "1", "-")])
    server = ThreadingHTTPServer(("127.0.0.1", 0), partial(Handler, directory=str(root)))
    server.requests = []
    threading.Thread(target=server.serve_forever, daemon=True).start()
    vm = Ciel(iso, mem=8, verbose=False)

    def command(args, status=0):
        start = len(vm.serial())
        vm.line("pkg " + args)
        assert vm.wait_for_serial("ring 3 exit status ", 15, start), vm.serial()[-700:]
        log = vm.serial()[start:]
        assert f"ring 3 exit status {status}\n" in log, log
        return log

    try:
        vm.start(extra=["-netdev", "user,id=lan", "-device", "e1000,netdev=lan,id=nic"])
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("text console ready", 15)
        url = f"http://10.0.2.2:{server.server_port}"
        command(f"repo {url}/main {primary}")
        command(f"repo add extra {url}/extra {secondary} Extras")
        command(f"repo add extra {url}/main {primary}", 1)
        command("update")
        assert server.requests == ["/main/v1/x86/index.idx", "/extra/v1/x86/index.idx"]
        assert "Repository ciel" in command("info common")
        assert "From extra" in command("search Extras")
        assert "From main" not in command("search Extras")
        assert len(server.requests) == 2
        # A signature valid for the first source must fail for the second.
        publish(root, "extra", main, [("common", "9", "-")])
        assert "1 updated, 1 failed" in command("update", 1)
        assert "common 1-1" in command("info extra:common")
        command("install extra:common")
        assert "/main/v1/x86/packages/" in server.requests[-2]
        assert "/extra/v1/x86/packages/" in server.requests[-1]
        assert "helper 1-1 [extra]" in command("list")
        assert "Repository extra" in command("info common")
        assert "pinned" in command("install ciel:common", 1)
        command("upgrade")
        assert "common 1-1 [extra]" in command("list")
        publish(root, "extra", extra, [("common", "2", "shared")])
        start = len(server.requests)
        command("update extra")
        assert server.requests[start:] == ["/extra/v1/x86/index.idx"]
        command("upgrade")
        assert "common 2-1 [extra]" in command("list")
        command(f"repo set extra {url}/main {primary}")
        assert "pinned" in command("install extra:common", 1)
        command("repo remove extra")
        assert "[extra]" not in command("search")
        command("upgrade")
        assert "common 2-1 [extra]" in command("list")
        command("verify")
        command("remove common")
        command("autoremove")
        assert "shared" not in command("list")
        command(f"repo add {url}/extra/ {secondary}")
        generated = "repo-" + sha256(f"{url}/extra".encode()).hexdigest()[:12]
        assert generated in command("repos")
        command("repo remove " + generated)
        print("Independent signatures, cache, dependency origins and pinned upgrades (8 MiB): OK")
    finally:
        vm.stop()
        vm.cleanup()
        server.shutdown()
        server.server_close()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        run(sys.argv[1], Path(tmp))
