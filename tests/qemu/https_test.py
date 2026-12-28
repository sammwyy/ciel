"""Local TLS interoperability without relying on public DNS or Internet access."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import socket
import ssl
import subprocess
import sys
import tempfile
import threading

from qemu_test import Ciel


def certificates(root):
    def openssl(*args):
        subprocess.run(["openssl", *args], cwd=root, check=True, stderr=subprocess.PIPE)

    for name in ("ca", "server"):
        openssl("genpkey", "-algorithm", "EC", "-pkeyopt", "ec_paramgen_curve:P-256",
                "-out", name + ".key")
    openssl("req", "-new", "-x509", "-key", "ca.key", "-subj", "/CN=Local Test CA",
            "-days", "2", "-addext", "basicConstraints=critical,CA:TRUE", "-out", "ca.pem")
    (root / "extensions").write_text("subjectAltName=DNS:files.test\nextendedKeyUsage=serverAuth\n")
    openssl("req", "-new", "-key", "server.key", "-subj", "/CN=files.test", "-out", "server.csr")
    openssl("x509", "-req", "-in", "server.csr", "-CA", "ca.pem", "-CAkey", "ca.key",
            "-days", "1", "-extfile", "extensions", "-out", "server.pem")
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(root / "server.pem", root / "server.key")
    return ctx


def run(iso, root, *, cpu, rng=False):
    requests = []
    context = certificates(root)
    version = ssl.TLSVersion.TLSv1_2 if cpu == "pentium" else ssl.TLSVersion.TLSv1_3
    context.minimum_version = context.maximum_version = version

    class Handler(BaseHTTPRequestHandler):
        def do_GET(self):
            if self.path == "/ca":
                data = (root / "ca.pem").read_bytes()
            elif self.path == "/part" and self.headers.get("Range") == "bytes=7-10":
                self.send_response(206)
                self.send_header("Content-Length", "4")
                self.send_header("Content-Range", "bytes 7-10/11")
                self.end_headers()
                self.wfile.write(b"part")
                return
            elif self.path in ("/upgrade", "/downgrade"):
                self.send_response(302)
                location = f"https://files.test:{port}/data" if self.path == "/upgrade" else origin + "/data"
                self.send_header("Location", location)
                self.end_headers()
                return
            else:
                requests.append((self.path, self.headers.get("User-Agent")))
                data = b"verified stream\n" * 2000
            self.send_response(200)
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)

    class Server6(ThreadingHTTPServer):
        address_family = socket.AF_INET6

    plain = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    plain6 = Server6(("::1", 0), Handler)
    secure = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    secure.socket = context.wrap_socket(secure.socket, server_side=True)
    secure6 = Server6(("::1", 0), Handler)
    secure6.socket = context.wrap_socket(secure6.socket, server_side=True)
    port = secure.server_port
    for server in (plain, plain6, secure, secure6):
        threading.Thread(target=server.serve_forever, daemon=True).start()
    vm = Ciel(iso, mem=8, verbose=False)

    def command(line, status=0):
        start = len(vm.serial())
        vm.line(line)
        assert vm.wait_for_serial(f"ring 3 exit status {status}\n", 12, start), \
            (line, vm.serial()[start:])

    try:
        devices = ["-cpu", cpu, "-netdev", "user,id=lan,ipv6-net=fd00::/64,ipv6-host=fd00::2",
                   "-device", "e1000,netdev=lan"]
        if rng:
            devices += ["-device", "virtio-rng-pci,disable-modern=on"]
        vm.start(extra=devices)
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("text console ready"), vm.serial()
        origin = f"http://10.0.2.2:{plain.server_port}"
        route = f"--resolve files.test:{port}:10.0.2.2"
        url = f"https://files.test:{port}/data"
        command(f"wget -qO /tmp/ca {origin}/ca")
        if cpu == "pentium" and not rng:
            start = len(vm.serial())
            command(f"curl --cacert /tmp/ca {route} -o /tmp/out {url}", 1)
            assert "secure random source" in vm.serial()[start:] and not requests, vm.serial()[start:]
            print("8 MiB Pentium: HTTPS fails closed without entropy: OK")
            return
        if rng:
            assert "VirtIO entropy source ready" in vm.serial(), vm.serial()
        command(f"curl {route} -o /tmp/out {url}", 1)
        command(f"curl --cacert /tmp/ca {route} -o /tmp/out {url}".replace("files.test", "wrong.test"), 1)
        assert not requests
        command(f"curl -L --cacert /tmp/ca {route} -o /tmp/out {url[:-4]}downgrade", 1)
        command(f"curl --cacert /tmp/ca {route} -o /tmp/out {url}")
        command(f"curl --cacert /tmp/ca {route} -r 7-10 -o /tmp/part {url[:-4]}part")
        command(f"wget --ca-certificate /tmp/ca {route} -O /tmp/copy {origin}/upgrade")
        assert [agent.split('/')[0] for _, agent in requests] == ["curl", "wget"], requests
        vm.run_program("sessionprobe", args="https", status=66)
        port6 = secure6.server_port
        fetch6 = (f"curl --cacert /tmp/ca --resolve files.test:{port6}:[fd00::2] "
                  f"-o /tmp/out6 https://files.test:{port6}/data")
        command(fetch6)
        assert len(requests) == 3
        command(fetch6.replace("files.test", "wrong.test").replace("/tmp/out6", "/tmp/bad6"), 1)
        assert len(requests) == 3
        vm.run_program("sessionprobe", args="https6", status=66)
        command(f"wget -qO /tmp/http6 http://[fd00::2]:{plain6.server_port}/data")
        assert len(requests) == 4
        vm.run_program("sessionprobe", args="http6", status=66)
        print(f"8 MiB {cpu} {version.name}: IPv6 HTTPS, DNS identity and payload: OK")
        print(f"8 MiB {cpu} {version.name}: trust, DNS identity, redirects and multi-record downloads: OK")
    finally:
        vm.stop()
        vm.cleanup()
        for server in (plain, plain6, secure, secure6):
            server.shutdown()
            server.server_close()


if __name__ == "__main__":
    for cpu, rng in (("max", False), ("pentium", False), ("pentium", True)):
        with tempfile.TemporaryDirectory() as tmp:
            run(sys.argv[1], Path(tmp), cpu=cpu, rng=rng)
