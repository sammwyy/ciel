"""HTTP body streaming and desktop progress during stalled network requests."""
import gzip
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import re
import sys
import threading

from qemu_test import Ciel


class Handler(BaseHTTPRequestHandler):
    stalled = threading.Event()
    release = threading.Event()
    ended = threading.Event()

    def log_message(self, *args):
        pass

    def do_HEAD(self):
        self.server.agents.append((self.command, self.path, self.headers.get_all("User-Agent")))
        self.send_response(200)
        self.end_headers()

    def do_GET(self):
        self.server.agents.append((self.command, self.path, self.headers.get_all("User-Agent")))
        if self.path in ("/one", "/two"):
            self.server.batch.append(self.client_address)
            self.protocol_version = "HTTP/1.1"
            self.close_connection = self.path == "/two"
            self.send_response(200)
            self.send_header("Content-Length", "4")
            self.end_headers()
            self.wfile.write(b"One\n" if self.path == "/one" else b"Two\n")
            return
        if self.path in ("/resume", "/changed"):
            retry = self.headers.get("Range")
            self.send_response(206 if retry else 200)
            if retry:
                assert retry == "bytes=4-7" and self.headers["If-Range"] == '"v1"'
                self.send_header("Content-Range", "bytes 4-7/8")
            self.send_header("Content-Length", "4" if retry else "8")
            self.send_header("ETag", '"v2"' if retry and self.path == "/changed" else '"v1"')
            self.end_headers()
            self.wfile.write(b"Two\n" if retry else b"One\n")
            return
        if self.path == "/gzip":
            assert self.headers["Accept-Encoding"] == "gzip"
            self.send_response(200)
            self.send_header("Transfer-Encoding", "chunked")
            self.send_header("Content-Encoding", "gzip")
            self.end_headers()
            for byte in gzip.compress(b"One\nTwo\n"):
                self.wfile.write(b"1\r\n%c\r\n" % byte)
            self.wfile.write(b"0\r\n\r\n")
            return
        if self.path in ("/first", "/second"):
            self.send_response(200)
            self.end_headers()
            self.wfile.write(self.path[1:].encode())
            return
        if self.path == "/slow":
            self.send_response(200)
            self.send_header("Content-Length", "12000")
            self.end_headers()
            self.wfile.write(b"first block")
            self.stalled.set()
            self.release.wait(12)
            self.ended.set()
            return
        if self.path == "/redirect":
            self.send_response(302)
            self.send_header("Location", "/data")
            self.end_headers()
            return
        if self.path == "/data":
            data = bytes(range(256)) * 1281
            self.send_response(200)
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
            return
        if self.path == "/chunks":
            if self.headers.get("Range"):
                self.protocol_version = "HTTP/1.1"
                part = self.headers["Range"]
                self.server.parts.append((self.client_address, part, self.headers.get("If-Range")))
                index = len(self.server.parts)
                self.close_connection = self.headers.get("Connection") == "close"
                self.send_response(206)
                self.send_header("Content-Length", "4")
                self.send_header("Content-Range", f"bytes {part[6:]}/8")
                self.send_header("ETag", '"changed"' if index == 4 else '"original"')
                self.end_headers()
                self.wfile.write(b"One\n" if part == "bytes=4-7" else b"Two\n")
                return
            self.send_response(200)
            self.send_header("Transfer-Encoding", "chunked")
            self.end_headers()
            self.wfile.write(b"4\r\nOne\n\r\n4\r\nTwo\n\r\n0\r\n\r\n")
            return
        self.send_response(200)
        self.send_header("Content-Length", "100")
        self.end_headers()
        self.wfile.write(b"short")


def run(iso):
    vm = Ciel(iso, mem=8, verbose=False)
    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    server.agents = []
    server.parts = []
    threading.Thread(target=server.serve_forever, daemon=True).start()
    url = f"http://10.0.2.2:{server.server_port}"

    def wait(marker, start=0, timeout=8):
        assert vm.wait_for_serial(marker, timeout, start=start), vm.serial()[-1600:]

    def command(line, status=0):
        start = len(vm.serial())
        vm.line(line)
        wait(f"ring 3 exit status {status}\n", start)

    try:
        vm.start(extra=["-netdev", "user,id=lan", "-device", "e1000,netdev=lan,id=nic"])
        vm.select_boot_mode("text")
        wait("text console ready", timeout=15)
        command(f"wget -O /tmp/data {url}/redirect")
        command(f"curl -fsS {url}/chunks > /tmp/chunks")
        command(f"curl -I {url}/head")
        command(f"wget --spider {url}/head")
        header = Path(__file__).resolve().parents[2] / "sdk/include/uapi/ciel/version.h"
        version = re.search(r'#define CIEL_VERSION "([^"]+)"', header.read_text())[1]
        wget, curl = [f"wget/{version} (Ciel)"], [f"curl/{version} (Ciel)"]
        assert server.agents == [
            ("GET", "/redirect", wget), ("GET", "/data", wget), ("GET", "/chunks", curl),
            ("HEAD", "/head", curl), ("HEAD", "/head", wget),
        ], server.agents
        vm.run_program("httpprobe", args=f"{url}/chunks", status=76)
        first = server.parts[0][0]
        assert server.parts[:2] == [(first, "bytes=4-7", None),
                                   (first, "bytes=0-3", '"original"')], server.parts
        command(f"curl -r 0-3 -o /tmp/part {url}/chunks")
        command(f"curl --range 0-3 -o /tmp/ignored {url}/first", 1)
        command("stat /tmp/ignored", 1)
        command(f"curl -r 4-3 {url}/first", 2)
        server.batch = []
        for path, mode in (("one", "batch"), ("resume", "retry"), ("changed", "changed"), ("gzip", "gzip")):
            vm.run_program("httpprobe", args=f"{url}/{path} {mode}", status=76)
        assert len(server.batch) == 2 and server.batch[0] == server.batch[1]
        print("libhttp: keep-alive, resume, changed validator and chunked gzip: OK")
        print("libhttp cancellation, chunks, persistent ranges and changed ETag rejection: OK")
        command(f"wget -qO /tmp/short {url}/short", 1)
        vm.run_program("sessionprobe", args="http", status=65)
        start = len(vm.serial())
        vm.line(f"wget -qO /tmp/cancelled {url}/slow &")
        assert Handler.stalled.wait(4), vm.serial()[-1000:]
        pid = re.search(r"spawned pid (\d+)", vm.serial()[start:])[1]
        command("/tests/hello.elf", 17)
        vm.run_program("sessionprobe", args=f"channels 10.0.2.2:{server.server_port}", status=75)
        command(f"curl -I {url}/head")
        assert not Handler.ended.is_set()
        print("8 MiB independent TCP channels and HTTP during a stalled download: OK")
        vm.kill_job(pid)
        command("stat /tmp/cancelled", 1)
        command(f"stat /tmp/.download-{pid}", 1)
        start = len(vm.serial())
        vm.line("ping -c1 10.0.2.2")
        wait("reply from 10.0.2.2", start, 2)
        vm.line("desktop")
        wait("[mem ] desktop:")
        vm.key("ctrl", "alt", "t")
        wait("[page] shell.elf", start)
        vm.cmd("set_link", name="nic", up=False)
        start = len(vm.serial())
        vm.line("dhcp")
        wait("spawned pid", start)
        pid = re.search(r"spawned pid (\d+)", vm.serial()[start:])[1]
        vm.key("ctrl", "alt", "t")
        wait("opened window 2 'Terminal'", start, 1)
        vm.key("alt", "f4")
        wait("closed window 2 'Terminal'", start, 1)
        vm.key("ctrl", "c")
        wait(f"killed pid {pid}", start, 1)
        vm.cmd("set_link", name="nic", up=True)
        command("ifconfig")
        command("dhcp")
        print("8 MiB HTTP binary, redirects, chunks, cancellation and DHCP responsiveness: OK")
    finally:
        Handler.release.set()
        vm.stop()
        vm.cleanup()
        server.shutdown()
        server.server_close()


if __name__ == "__main__":
    run(sys.argv[1])
