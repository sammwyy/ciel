"""Exercise real navigation with a private HTTP fixture, no public network."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from queue import Queue
import gzip
import sys
import threading

from qemu_test import Ciel


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_GET(self):
        self.server.requests.put((self.path, self.headers.get("User-Agent")))
        typ = "text/html"
        if self.path == "/start":
            self.send_response(302)
            self.send_header("Location", "/guide/index.html")
            self.end_headers()
            return
        if self.path == "/guide/index.html":
            body = b"""<!doctype html><title>Local guide</title>
                <link rel=stylesheet href="page.css"><script src="/script.js">
                document.write('<a href="/script">bad</a>')</script>
                <h1>Surftable test</h1>
                <div class="skip"><a href="/hidden">Hidden</a></div>
                <a href="../next?a=1&amp;b=2">Read next</a>
                <img src="icon.bmp" alt="Picture">"""
        elif self.path == "/guide/page.css":
            typ = "text/css"
            body = b".skip {display:none} h1 {color:#123; text-align:center}"
        elif self.path == "/guide/icon.bmp":
            typ = "image/bmp"
            body = self.server.image
        elif self.path == "/large":
            body = b"x" * (128 * 1024 + 1)
        else:
            body = b"<p>Second page</p>"
        self.send_response(200)
        if self.path == "/guide/index.html":
            body = gzip.compress(body)
            self.send_header("Content-Encoding", "gzip")
        self.send_header("Content-Type", typ)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


def run(iso):
    vm = Ciel(iso, mem=8, verbose=False)
    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    server.image = (Path(iso).parent / "rootfs/apps/image_viewer.app/assets/demo.bmp").read_bytes()
    server.requests = Queue()
    threading.Thread(target=server.serve_forever, daemon=True).start()

    def expect(*paths):
        for path in paths:
            request, agent = server.requests.get(timeout=10)
            assert request == path and agent.startswith("Surftable/"), (request, agent)

    try:
        vm.start(extra=["-netdev", "user,id=lan", "-device", "e1000,netdev=lan"])
        assert vm.wait_for_serial("[mem ] desktop:")
        vm.key("ctrl", "alt", "t")
        assert vm.wait_for_serial("[page] shell.elf")
        vm.start_jobs("surftable", "'Surftable'")
        vm.key("ctrl", "l")
        vm.line(f"http://10.0.2.2:{server.server_port}/start")
        guide = ("/guide/index.html", "/guide/page.css", "/guide/icon.bmp")
        expect("/start", *guide)
        vm.key("tab")
        vm.key("ret")
        expect("/next?a=1&b=2")
        vm.key("ctrl", "left")
        expect(*guide)
        vm.key("ctrl", "right")
        expect("/next?a=1&b=2")
        vm.key("f5")
        expect("/next?a=1&b=2")
        # An oversized body must not replace the current page or add history.
        vm.key("ctrl", "l")
        vm.line(f"http://10.0.2.2:{server.server_port}/large")
        expect("/large")
        vm.key("f5")
        expect("/next?a=1&b=2")
        start = len(vm.serial())
        vm.key("alt", "f4")
        assert vm.wait_for_serial("exit surftable.elf:", 8, start), vm.serial()[-600:]
        assert "ring 3 exit status 0\n" in vm.serial()[start:]
        vm.start_jobs("open /apps/surftable.app/assets/help.html", "'Surftable'")
        start = len(vm.serial())
        vm.key("alt", "f4")
        assert vm.wait_for_serial("exit surftable.elf:", 8, start), vm.serial()[-600:]
        assert "ring 3 exit status 0\n" in vm.serial()[start:]
        print("8 MiB Surftable: HTML dispatch, gzip, CSS, image, links, history and page limit: OK")
    finally:
        vm.stop()
        vm.cleanup()
        server.shutdown()
        server.server_close()


if __name__ == "__main__":
    run(sys.argv[1])
