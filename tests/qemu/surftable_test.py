"""Exercise real navigation with a private HTTP fixture, no public network."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from queue import Queue
import gzip
import struct
import subprocess
import sys
import threading
import time

from qemu_test import Ciel


def movie(jpeg):
    def chunk(tag, data):
        return tag + struct.pack("<I", len(data)) + data + b"\0" * (len(data) % 2)

    header = struct.pack("<14I", 250000, 0, 0, 0, 4, 0, 1, 0, 160, 160, 0, 0, 0, 0)
    hdrl = chunk(b"LIST", b"hdrl" + chunk(b"avih", header))
    frames = chunk(b"LIST", b"movi" + chunk(b"00dc", jpeg) * 4)
    return chunk(b"RIFF", b"AVI " + hdrl + frames)


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_POST(self):
        self.server.posts.put((self.path, self.rfile.read(int(self.headers["Content-Length"])),
                               self.headers.get_content_type()))
        self.send_response(303)
        self.send_header("Location", "/saved")
        self.end_headers()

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
                <link rel=stylesheet href="page.css">
                <link rel=stylesheet href="http://10.0.2.2:1/other.css"><script src="/script.js">
                document.write('<a href="/script">bad</a>')</script>
                <h1>Surftable test</h1>
                <div class="skip"><a href="/hidden">Hidden</a></div>
                <main class="columns"><aside><a href="/later">More</a></aside>
                <section><a href="../next?a=1&amp;b=2">Read next</a></section></main>
                <img src="icon.bmp" alt="Picture">"""
        elif self.path == "/guide/page.css":
            typ = "text/css"
            body = b"""h1 {color:#123; text-align:center}
                .columns {display:grid;grid-template-columns:1fr 1fr}
                @media (width <= 800px) {
                    .skip {display:none}
                    section {order:-1;grid-column:1/-1}
                }"""
        elif self.path == "/guide/icon.bmp":
            typ = "image/bmp"
            body = self.server.image
        elif self.path == "/large":
            body = b"<p>one two three four five six seven</p>" * 6000 + b'<a href="/bottom">End</a>'
        elif self.path == "/slow":
            self.server.resume.wait(timeout=15)
            return
        elif self.path == "/forms":
            body = b"""<style>form{display:flex;gap:8px}main{display:grid;
                grid-template-columns:repeat(2,1fr);gap:12px}</style>
                <form action="/search?discard"><input name="q" required>
                <input name="lang" type="hidden" value="es">
                <input type="checkbox" name="on" checked>
                <input type="checkbox" name="off">
                <input type="submit" name="submit" value="Search"></form>
                <main><span>First</span><span>Second</span></main>"""
        elif self.path == "/edit":
            body = b"""<form action="submit" method="POST"><input name=x>
                <select name=sort><option value="old">Old</option><option value="new">New</option></select>
                <textarea name=message></textarea>
                <button name=go value=yes>Save</button></form>"""
        elif self.path == "/attachment":
            body = b'<a href="http://10.0.2.2:%d/from-file">Saved</a>' % self.server.server_port
        elif self.path == "/My%20Cool%20File%20%281%29.html":
            body = b'<a href="http://10.0.2.2:%d/from-decoded">Decoded</a>' % self.server.server_port
        elif self.path == "/stream.bin":
            typ, body = "application/octet-stream", b"S" * (200 * 1024)
        elif self.path == "/empty.bin":
            typ, body = "application/octet-stream", b""
        elif self.path == "/controls":
            body = b"""<a href="/menu">Test link</a><br>
                <audio controls><source src="/tone.wav"></audio><br>
                <video controls width="160" height="160" src="/clip.avi"></video>"""
        elif self.path == "/tone.wav":
            typ, body = "audio/wav", self.server.tone
        elif self.path == "/clip.avi":
            typ, body = "video/x-msvideo", self.server.clip
        elif self.path == "/unavailable":
            self.send_response(503)
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        else:
            body = b"<p>Second page</p>"
        self.send_response(200)
        if self.path == "/attachment":
            self.send_header("Content-Disposition", 'attachment; filename="../Saved.html"')
        if self.path == "/My%20Cool%20File%20%281%29.html":
            self.send_header("Content-Disposition", "attachment")
        if self.path in ("/guide/index.html", "/large"):
            body = gzip.compress(body)
            self.send_header("Content-Encoding", "gzip")
        self.send_header("Content-Type", typ)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


def run(iso):
    vm = Ciel(iso, mem=8, verbose=False)
    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    root = Path(__file__).resolve().parents[2]
    for ext in ("bmp", "wav"):
        subprocess.run([sys.executable, root / f"tools/gen_sample_{ext}.py",
                        Path(vm.tmp) / f"demo.{ext}"], check=True)
    server.image = (Path(vm.tmp) / "demo.bmp").read_bytes()
    server.tone = (Path(vm.tmp) / "demo.wav").read_bytes()
    server.clip = movie((root / "apps/media_player/cover.jpg").read_bytes())
    server.requests = Queue()
    server.posts = Queue()
    server.resume = threading.Event()
    threading.Thread(target=server.serve_forever, daemon=True).start()

    def expect(*paths):
        for path in paths:
            request, agent = server.requests.get(timeout=10)
            assert request == path and agent.startswith("Surftable/"), (request, agent)

    def navigate(path):
        vm.key("ctrl", "l")
        vm.line(f"10.0.2.2:{server.server_port}{path}")

    def right_click(x, y):
        vm.cmd("input-send-event", events=[
            {"type": "abs", "data": {"axis": axis, "value": round(p * 32767 / end)}}
            for axis, p, end in (("x", x, 799), ("y", y, 599))])
        time.sleep(.15)
        for down in (True, False):
            vm.cmd("input-send-event", events=[
                {"type": "btn", "data": {"button": "right", "down": down}}])
            time.sleep(.12)

    def done(start, count=1):
        deadline = time.monotonic() + 12
        while vm.serial()[start:].count("exit fetch.elf:") < count:
            assert time.monotonic() < deadline, vm.serial()[-1000:]
            time.sleep(.05)
        assert "KERNEL PANIC" not in vm.serial()
        time.sleep(.18)

    try:
        vm.start(extra=["-netdev", "user,id=lan", "-device", "e1000,netdev=lan",
                        "-device", "piix3-usb-uhci,id=host", "-device", "usb-tablet,bus=host.0"])
        assert vm.wait_for_serial("[mem ] desktop:")
        vm.key("ctrl", "alt", "t")
        assert vm.wait_for_serial("[page] shell.elf")
        start = len(vm.serial())
        vm.start_jobs("surftable", "'Surftable'")
        done(start)
        start = len(vm.serial())
        navigate("/start")
        guide = ("/guide/index.html", "/guide/page.css", "/guide/icon.bmp")
        expect("/start", *guide)
        done(start, 3)
        assert "libbmp.so.1" in vm.serial()[start:]
        start = len(vm.serial())
        vm.key("tab")
        vm.key("ret")
        expect("/next?a=1&b=2")
        done(start)
        start = len(vm.serial())
        vm.key("ctrl", "left")
        expect(*guide)
        done(start, 3)
        start = len(vm.serial())
        vm.key("ctrl", "right")
        expect("/next?a=1&b=2")
        done(start)
        start = len(vm.serial())
        vm.key("f5")
        expect("/next?a=1&b=2")
        done(start)
        start = len(vm.serial())
        navigate("/large")
        expect("/large")
        done(start)
        vm.key("end")
        vm.key("tab")
        vm.key("ret")
        expect("/bottom")
        done(start, 2)
        start = len(vm.serial())
        vm.key("ctrl", "t")
        done(start)
        navigate("/slow")
        expect("/slow")
        # The previous tab is usable even while this request is blocked.
        vm.key("ctrl", "shift", "tab")
        start = len(vm.serial())
        vm.key("f5")
        expect("/bottom")
        done(start)
        vm.key("ctrl", "tab")
        vm.key("esc")
        start = len(vm.serial())
        navigate("/forms")
        expect("/forms")
        assert not server.resume.is_set()
        server.resume.set()
        done(start)
        vm.key("ctrl", "k")
        vm.line("one & two")
        expect("/search?q=one+%26+two&lang=es&on=on")
        done(start, 2)
        start = len(vm.serial())
        navigate("/unavailable")
        expect("/unavailable")
        done(start)
        vm.key("ret")
        expect("/unavailable")
        done(start, 2)
        vm.key("ctrl", "left")
        vm.key("f5")
        expect("/search?q=one+%26+two&lang=es&on=on")
        done(start, 3)
        vm.key("ctrl", "w")
        vm.key("f5")
        expect("/bottom")
        done(start, 4)
        start = len(vm.serial())
        navigate("/edit")
        expect("/edit")
        done(start)
        vm.key("tab")
        vm.type("a=b")
        vm.key("tab")
        vm.key("down")
        vm.key("tab")
        vm.line("hello")
        vm.type("there")
        vm.key("tab")
        vm.key("ret")
        assert server.posts.get(timeout=8) == ("/submit", b"x=a%3Db&sort=new&message=hello%0D%0Athere&go=yes",
                                               "application/x-www-form-urlencoded")
        expect("/saved")
        done(start, 2)
        for path, key in (("/empty.bin", "esc"), ("/attachment", "ret")):
            start = len(vm.serial())
            navigate(path)
            expect(path)
            assert vm.wait_for_serial("'Save as'", 8, start), vm.serial()[-600:]
            time.sleep(.25)
            vm.key(key)
            assert vm.wait_for_serial("exit file_dialog.elf", 8, start), vm.serial()[-600:]
            time.sleep(.35)
        # Reopen the exact response as a local page. An extra NUL or a
        # server-supplied directory in the filename would break this link.
        start = len(vm.serial())
        vm.key("ctrl", "l")
        vm.line("/users/sammy/downloads/Saved.html")
        done(start)
        vm.key("tab")
        vm.key("ret")
        expect("/from-file")
        done(start, 2)
        # Percent-encoded download URL must decode to "My Cool File (1).html".
        start = len(vm.serial())
        navigate("/My%20Cool%20File%20%281%29.html")
        expect("/My%20Cool%20File%20%281%29.html")
        assert vm.wait_for_serial("'Save as'", 8, start), vm.serial()[-600:]
        time.sleep(.25)
        vm.key("ret")
        assert vm.wait_for_serial("exit file_dialog.elf", 8, start), vm.serial()[-600:]
        time.sleep(.35)
        start = len(vm.serial())
        vm.key("ctrl", "l")
        vm.line("/users/sammy/downloads/My Cool File (1).html")
        done(start)
        vm.key("tab")
        vm.key("ret")
        expect("/from-decoded")
        done(start, 2)
        # Large download (>128 KiB pre-decision cap) must pause fetch.elf until
        # Save As is accepted, then resume and move .partialdownload to final path.
        start = len(vm.serial())
        navigate("/stream.bin")
        expect("/stream.bin")
        assert vm.wait_for_serial("'Save as'", 8, start), vm.serial()[-600:]
        time.sleep(.35)
        assert "exit fetch.elf:" not in vm.serial()[start:], "fetch should pause at pre-decision cap"
        vm.key("ret")
        assert vm.wait_for_serial("exit file_dialog.elf", 8, start), vm.serial()[-600:]
        done(start)
        time.sleep(.35)
        start = len(vm.serial())
        navigate("/controls")
        expect("/controls")
        done(start)
        right_click(103, 173)
        vm.key("down")
        vm.key("ret")
        expect("/menu")
        done(start, 2)
        vm.key("ctrl", "w")
        vm.key("tab")
        vm.key("tab")
        vm.key("ret")
        expect("/tone.wav")
        assert vm.wait_for_serial("opened stereo PCM", 6, start), vm.serial()[-700:]
        vm.key("spc")
        vm.key("tab")
        vm.key("ret")
        expect("/clip.avi")
        done(start, 4)
        time.sleep(1.2)
        # Once the last frame expires, Play must restart the movie.
        vm.key("ret")
        expect("/clip.avi")
        done(start, 5)
        start = len(vm.serial())
        vm.key("alt", "f4")
        assert vm.wait_for_serial("exit surftable.elf:", 8, start), vm.serial()[-600:]
        assert "ring 3 exit status 0\n" in vm.serial()[start:]
        start = len(vm.serial())
        vm.start_jobs("open /apps/surftable.app/assets/help.html", "'Surftable'")
        done(start)
        start = len(vm.serial())
        vm.key("alt", "f4")
        assert vm.wait_for_serial("exit surftable.elf:", 8, start), vm.serial()[-600:]
        assert "ring 3 exit status 0\n" in vm.serial()[start:]
        print("8 MiB Surftable: navigation, tabs, forms, downloads, context menu, PCM and AVI controls: OK")
    finally:
        server.resume.set()
        vm.stop()
        vm.cleanup()
        server.shutdown()
        server.server_close()


if __name__ == "__main__":
    run(sys.argv[1])
