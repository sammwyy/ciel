#!/usr/bin/env python3
"""Boot Ciel in QEMU and expose password-protected VNC in a web browser.

Starts QEMU via tools/run.sh --vnc with password authentication enabled,
sets the VNC password over a private QMP socket, and runs a single-port
HTTP + RFC 6455 WebSocket-to-VNC proxy bound to all interfaces by default.
"""

import argparse
import asyncio
import base64
import hashlib
import json
import mimetypes
import os
import secrets
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import time
from urllib.parse import unquote, urlsplit

WS_GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
MAX_HTTP_HEADER_BYTES = 16384
MAX_WS_FRAME_BYTES = 16 * 1024 * 1024
PASSWORD_ALPHABET = "ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz23456789"
TOOLS_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.dirname(TOOLS_DIR)
DEFAULT_CLIENT_HTML = os.path.join(TOOLS_DIR, "vncweb.html")


def generate_password(length=8):
    return "".join(secrets.choice(PASSWORD_ALPHABET) for _ in range(length))


def find_free_vnc_port(start=5900, end=5999):
    for port in range(start, end + 1):
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
            s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            try:
                s.bind(("127.0.0.1", port))
                return port
            except OSError:
                continue
    raise RuntimeError(f"no free TCP port found in range {start}-{end}")


def detect_lan_ip():
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
            s.connect(("192.0.2.1", 80))
            ip = s.getsockname()[0]
            if ip and not ip.startswith("127."):
                return ip
    except OSError:
        pass
    return None


def qmp_command(sock_file, execute, **arguments):
    req = {"execute": execute}
    if arguments:
        req["arguments"] = arguments
    sock_file.write(json.dumps(req) + "\n")
    sock_file.flush()
    while True:
        line = sock_file.readline()
        if not line:
            raise RuntimeError("QMP connection closed unexpectedly")
        msg = json.loads(line)
        if "event" in msg:
            continue
        if "error" in msg:
            raise RuntimeError(f"QMP {execute} failed: {msg['error']}")
        return msg.get("return")


def configure_vnc_password_via_qmp(qmp_path, password, proc=None, timeout=15.0):
    deadline = time.monotonic() + timeout
    sock = None
    while time.monotonic() < deadline:
        if proc is not None and proc.poll() is not None:
            raise RuntimeError(f"QEMU exited early with status {proc.returncode}")
        try:
            sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            sock.settimeout(5.0)
            sock.connect(qmp_path)
            break
        except OSError:
            if sock is not None:
                sock.close()
                sock = None
            time.sleep(0.1)
    if sock is None:
        raise RuntimeError("timed out waiting for QEMU QMP socket")

    try:
        with sock.makefile("rw", encoding="utf-8", newline="\n") as f:
            greeting = f.readline()
            if not greeting:
                raise RuntimeError("QMP closed before greeting")
            qmp_command(f, "qmp_capabilities")
            qmp_command(f, "set_password", protocol="vnc", password=password)
    finally:
        sock.close()


def ws_accept_value(key):
    digest = hashlib.sha1((key.strip() + WS_GUID).encode("ascii")).digest()
    return base64.b64encode(digest).decode("ascii")


def encode_ws_frame(opcode, payload=b""):
    length = len(payload)
    first = 0x80 | (opcode & 0x0F)
    if length < 126:
        header = struct.pack("!BB", first, length)
    elif length < 65536:
        header = struct.pack("!BBH", first, 126, length)
    else:
        header = struct.pack("!BBQ", first, 127, length)
    return header + payload


def unmask_payload(payload, mask):
    if not payload:
        return b""
    repeated = (mask * ((len(payload) // 4) + 1))[:len(payload)]
    xored = int.from_bytes(payload, "big") ^ int.from_bytes(repeated, "big")
    return xored.to_bytes(len(payload), "big")


async def read_ws_frame(reader):
    hdr = await reader.readexactly(2)
    b0, b1 = hdr[0], hdr[1]
    fin = (b0 & 0x80) != 0
    opcode = b0 & 0x0F
    masked = (b1 & 0x80) != 0
    length = b1 & 0x7F
    if length == 126:
        (length,) = struct.unpack("!H", await reader.readexactly(2))
    elif length == 127:
        (length,) = struct.unpack("!Q", await reader.readexactly(8))
    if length > MAX_WS_FRAME_BYTES:
        raise ValueError(f"WebSocket frame too large ({length} bytes)")
    mask = await reader.readexactly(4) if masked else b""
    payload = await reader.readexactly(length) if length else b""
    if masked:
        payload = unmask_payload(payload, mask)
    return fin, opcode, payload


def set_tcp_nodelay(writer):
    sock = writer.get_extra_info("socket")
    if sock is not None:
        try:
            sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        except OSError:
            pass


class VncWebProxy:
    def __init__(self, vnc_host, vnc_port, html_path=DEFAULT_CLIENT_HTML, novnc_dir=None):
        self.vnc_host = vnc_host
        self.vnc_port = vnc_port
        self.html_path = html_path
        self.novnc_dir = os.path.realpath(novnc_dir) if novnc_dir else None
        self._active_writers = set()

    def close_all(self):
        for writer in list(self._active_writers):
            try:
                writer.close()
            except OSError:
                pass

    async def handle_client(self, reader, writer):
        self._active_writers.add(writer)
        set_tcp_nodelay(writer)
        try:
            await self._dispatch_client(reader, writer)
        finally:
            self._active_writers.discard(writer)
            try:
                writer.close()
            except OSError:
                pass

    async def _dispatch_client(self, reader, writer):
        try:
            raw_headers = await asyncio.wait_for(
                reader.readuntil(b"\r\n\r\n"), timeout=10.0
            )
            if len(raw_headers) > MAX_HTTP_HEADER_BYTES:
                await self._send_http(writer, 431, "Request Header Fields Too Large",
                                      b"Headers too large\n")
                return
        except (asyncio.IncompleteReadError, asyncio.LimitOverrunError,
                asyncio.TimeoutError, ConnectionError):
            return

        lines = raw_headers.decode("iso-8859-1", errors="replace").split("\r\n")
        if not lines or not lines[0]:
            writer.close()
            return
        parts = lines[0].split(" ", 2)
        if len(parts) != 3:
            await self._send_http(writer, 400, "Bad Request", b"Bad request\n")
            return
        method, target, _ = parts

        headers = {}
        for line in lines[1:]:
            if ":" in line:
                k, v = line.split(":", 1)
                headers[k.strip().lower()] = v.strip()

        path = unquote(urlsplit(target).path)
        upgrade = headers.get("upgrade", "").lower()
        connection = headers.get("connection", "").lower()

        if (method == "GET" and path in ("/websockify", "/ws")
                and upgrade == "websocket" and "upgrade" in connection
                and "sec-websocket-key" in headers):
            await self._handle_websocket(reader, writer, headers)
            return

        if method not in ("GET", "HEAD"):
            await self._send_http(writer, 405, "Method Not Allowed",
                                  b"Method not allowed\n",
                                  extra_headers={"Allow": "GET, HEAD"})
            return

        await self._handle_http(writer, method, path)

    async def _send_http(self, writer, status, reason, body,
                         content_type="text/plain; charset=utf-8",
                         extra_headers=None, head_only=False):
        hdrs = [
            f"HTTP/1.1 {status} {reason}",
            f"Content-Type: {content_type}",
            f"Content-Length: {len(body)}",
            "Cache-Control: no-store",
            "Connection: close",
        ]
        if extra_headers:
            for k, v in extra_headers.items():
                hdrs.append(f"{k}: {v}")
        resp = ("\r\n".join(hdrs) + "\r\n\r\n").encode("ascii")
        if not head_only:
            resp += body
        try:
            writer.write(resp)
            await writer.drain()
        except ConnectionError:
            pass
        finally:
            writer.close()

    async def _handle_http(self, writer, method, path):
        head_only = method == "HEAD"
        if self.novnc_dir:
            if path in ("", "/"):
                await self._send_http(
                    writer, 302, "Found", b"",
                    extra_headers={"Location": "/vnc.html?path=websockify&resize=scale"},
                    head_only=head_only,
                )
                return
            rel = path.lstrip("/")
            candidate = os.path.realpath(os.path.join(self.novnc_dir, rel))
            if (os.path.commonpath([self.novnc_dir, candidate]) != self.novnc_dir
                    or not os.path.isfile(candidate)):
                await self._send_http(writer, 404, "Not Found", b"Not found\n",
                                      head_only=head_only)
                return
            ctype, _ = mimetypes.guess_type(candidate)
            with open(candidate, "rb") as f:
                data = f.read()
            await self._send_http(writer, 200, "OK", data,
                                  content_type=ctype or "application/octet-stream",
                                  head_only=head_only)
            return

        if path in ("", "/", "/index.html", "/vnc.html"):
            with open(self.html_path, "rb") as f:
                data = f.read()
            await self._send_http(writer, 200, "OK", data,
                                  content_type="text/html; charset=utf-8",
                                  head_only=head_only)
            return
        if path == "/favicon.ico":
            await self._send_http(writer, 204, "No Content", b"", head_only=True)
            return
        await self._send_http(writer, 404, "Not Found", b"Not found\n",
                              head_only=head_only)

    async def _handle_websocket(self, ws_reader, ws_writer, headers):
        accept = ws_accept_value(headers["sec-websocket-key"])
        protocols = [
            p.strip() for p in headers.get("sec-websocket-protocol", "").split(",")
            if p.strip()
        ]
        try:
            vnc_reader, vnc_writer = await asyncio.wait_for(
                asyncio.open_connection(self.vnc_host, self.vnc_port), timeout=5.0
            )
        except OSError:
            await self._send_http(ws_writer, 502, "Bad Gateway",
                                  b"Could not connect to QEMU VNC server\n")
            return

        set_tcp_nodelay(vnc_writer)
        resp_lines = [
            "HTTP/1.1 101 Switching Protocols",
            "Upgrade: websocket",
            "Connection: Upgrade",
            f"Sec-WebSocket-Accept: {accept}",
        ]
        if "binary" in protocols:
            resp_lines.append("Sec-WebSocket-Protocol: binary")
        ws_writer.write(("\r\n".join(resp_lines) + "\r\n\r\n").encode("ascii"))
        await ws_writer.drain()

        async def ws_to_vnc():
            try:
                while True:
                    _, opcode, payload = await read_ws_frame(ws_reader)
                    if opcode in (0x0, 0x1, 0x2):  # continuation, text, binary
                        if payload:
                            vnc_writer.write(payload)
                            await vnc_writer.drain()
                    elif opcode == 0x8:  # close
                        ws_writer.write(encode_ws_frame(0x8, payload[:2]))
                        await ws_writer.drain()
                        break
                    elif opcode == 0x9:  # ping
                        ws_writer.write(encode_ws_frame(0xA, payload[:125]))
                        await ws_writer.drain()
                    elif opcode == 0xA:  # pong
                        continue
            except (asyncio.IncompleteReadError, ConnectionError, ValueError):
                pass

        async def vnc_to_ws():
            try:
                while True:
                    data = await vnc_reader.read(65536)
                    if not data:
                        break
                    ws_writer.write(encode_ws_frame(0x2, data))
                    await ws_writer.drain()
            except ConnectionError:
                pass

        t1 = asyncio.create_task(ws_to_vnc())
        t2 = asyncio.create_task(vnc_to_ws())
        try:
            _, pending = await asyncio.wait(
                (t1, t2), return_when=asyncio.FIRST_COMPLETED
            )
            for task in pending:
                task.cancel()
            await asyncio.gather(*pending, return_exceptions=True)
        finally:
            vnc_writer.close()
            ws_writer.close()


def parse_args(argv=None):
    parser = argparse.ArgumentParser(
        description="Boot Ciel in QEMU and expose password-protected VNC over HTTP/WebSocket."
    )
    parser.add_argument(
        "--host",
        default=os.environ.get("VNC_WEB_HOST", "0.0.0.0"),
        help="Web server bind address (default: 0.0.0.0, env: VNC_WEB_HOST)",
    )
    parser.add_argument(
        "--port",
        type=int,
        default=int(os.environ.get("VNC_WEB_PORT", "6080")),
        help="Web server TCP port (default: 6080, env: VNC_WEB_PORT)",
    )
    parser.add_argument(
        "--password",
        default=os.environ.get("VNC_PASSWORD"),
        help="VNC password (default: random 8-char password, env: VNC_PASSWORD)",
    )
    parser.add_argument(
        "--vnc-port",
        type=int,
        default=int(os.environ["VNC_PORT"]) if os.environ.get("VNC_PORT") else None,
        help="Internal QEMU VNC TCP port >= 5900 (default: auto, env: VNC_PORT)",
    )
    parser.add_argument(
        "--expose-vnc",
        action="store_true",
        default=os.environ.get("VNC_EXPOSE", "").lower() in ("1", "true", "yes"),
        help="Also bind QEMU raw VNC on 0.0.0.0 (env: VNC_EXPOSE=1)",
    )
    parser.add_argument(
        "--iso",
        default=os.environ.get("ISO", "build/ciel.iso"),
        help="Path to Ciel ISO image (default: build/ciel.iso, env: ISO)",
    )
    parser.add_argument(
        "--mem",
        default=os.environ.get("MEM", "256"),
        help="Guest memory in MiB (default: 256, env: MEM)",
    )
    parser.add_argument(
        "--qemu",
        default=os.environ.get("QEMU", "qemu-system-i386"),
        help="QEMU binary (default: qemu-system-i386, env: QEMU)",
    )
    parser.add_argument(
        "--serial-stdio",
        action="store_true",
        help="Multiplex Ciel serial output onto the terminal",
    )
    parser.add_argument(
        "--novnc-dir",
        default=os.environ.get("NOVNC_DIR"),
        help="Optional directory with noVNC assets to serve instead of built-in client",
    )
    parser.add_argument(
        "qemu_args",
        nargs=argparse.REMAINDER,
        help="Extra arguments passed through to QEMU (prefix with --)",
    )
    args = parser.parse_args(argv)
    if args.qemu_args and args.qemu_args[0] == "--":
        args.qemu_args = args.qemu_args[1:]
    return args


def stop_process(proc):
    if proc is None or proc.poll() is not None:
        return
    try:
        proc.terminate()
        proc.wait(timeout=5)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait()
    except OSError:
        pass


async def serve(args):
    iso_path = args.iso if os.path.isabs(args.iso) else os.path.join(REPO_ROOT, args.iso)
    if not os.path.isfile(iso_path):
        print(f"error: {args.iso} not found - run 'make' first", file=sys.stderr)
        return 1

    if shutil.which(args.qemu) is None:
        print(f"error: QEMU binary '{args.qemu}' not found in PATH", file=sys.stderr)
        return 1

    if args.novnc_dir and not os.path.isdir(args.novnc_dir):
        print(f"error: --novnc-dir '{args.novnc_dir}' does not exist", file=sys.stderr)
        return 1

    password = args.password
    generated = False
    if password is None:
        password = generate_password(8)
        generated = True
    elif password == "":
        print("error: VNC password cannot be empty", file=sys.stderr)
        return 1

    if len(password) > 8:
        print(
            "warning: standard VNC (RFB) authentication only uses the first 8 characters of the password",
            file=sys.stderr,
        )

    if args.vnc_port is not None:
        if args.vnc_port < 5900:
            print("error: --vnc-port must be >= 5900", file=sys.stderr)
            return 1
        vnc_port = args.vnc_port
    else:
        vnc_port = find_free_vnc_port()

    vnc_display = vnc_port - 5900
    vnc_bind = "0.0.0.0" if args.expose_vnc else "127.0.0.1"

    tmp_dir = tempfile.mkdtemp(prefix="ciel-vncweb-")
    qmp_path = os.path.join(tmp_dir, "qmp.sock")
    proc = None

    try:
        run_sh = os.path.join(TOOLS_DIR, "run.sh")
        cmd = [run_sh, "--vnc"]
        if args.serial_stdio:
            cmd.append("--serial-stdio")
        cmd += ["-qmp", f"unix:{qmp_path},server,nowait"]
        cmd += args.qemu_args

        env = os.environ.copy()
        env["ISO"] = iso_path
        env["MEM"] = str(args.mem)
        env["QEMU"] = args.qemu
        env["VNC"] = f"{vnc_bind}:{vnc_display},password=on"
        env.setdefault("AUDIODEV", "driver=none,id=ciel-audio")

        proc = subprocess.Popen(cmd, cwd=REPO_ROOT, env=env)
        configure_vnc_password_via_qmp(qmp_path, password, proc=proc)

        proxy = VncWebProxy("127.0.0.1", vnc_port, novnc_dir=args.novnc_dir)
        server = await asyncio.start_server(
            proxy.handle_client, args.host, args.port, reuse_address=True
        )

        stop_event = asyncio.Event()
        user_stopped = False

        def request_stop():
            nonlocal user_stopped
            user_stopped = True
            stop_event.set()

        loop = asyncio.get_running_loop()
        for sig in (signal.SIGINT, signal.SIGTERM):
            try:
                loop.add_signal_handler(sig, request_stop)
            except NotImplementedError:
                pass

        lan_ip = detect_lan_ip() if args.host in ("0.0.0.0", "::", "") else None
        print("")
        print("Ciel VNC web server ready:")
        if args.host in ("0.0.0.0", ""):
            print(f"  Local   : http://127.0.0.1:{args.port}/")
            if lan_ip:
                print(f"  Network : http://{lan_ip}:{args.port}/")
            print(f"  Listen  : 0.0.0.0:{args.port} (all interfaces)")
        else:
            print(f"  URL     : http://{args.host}:{args.port}/")
        pw_note = " (auto-generated)" if generated else ""
        print(f"  VNC pass: {password}{pw_note}")
        if args.expose_vnc:
            print(f"  Raw VNC : 0.0.0.0:{vnc_port} (display :{vnc_display})")
        if not args.serial_stdio:
            print("  Serial  : build/ciel-serial.log")
        print("Press Ctrl+C to stop QEMU and the web server.")
        print("", flush=True)

        async def watch_qemu():
            while not stop_event.is_set():
                if proc.poll() is not None:
                    print(f"QEMU exited (status {proc.returncode}).", flush=True)
                    stop_event.set()
                    return
                await asyncio.sleep(0.25)

        watcher = asyncio.create_task(watch_qemu())
        try:
            await stop_event.wait()
        finally:
            watcher.cancel()
            await asyncio.gather(watcher, return_exceptions=True)
            server.close()
            proxy.close_all()
            stop_process(proc)
            try:
                await asyncio.wait_for(server.wait_closed(), timeout=2.0)
            except asyncio.TimeoutError:
                pass
        return 0 if user_stopped else (proc.returncode or 0)
    finally:
        stop_process(proc)
        shutil.rmtree(tmp_dir, ignore_errors=True)


def main(argv=None):
    args = parse_args(argv)
    try:
        return asyncio.run(serve(args))
    except KeyboardInterrupt:
        return 0
    except RuntimeError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
