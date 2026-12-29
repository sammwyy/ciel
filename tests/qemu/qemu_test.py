#!/usr/bin/env python3
"""Headless QMP driver and low-memory desktop integration test."""

import argparse
import json
import os
import re
import shutil
import socket
import subprocess
import tempfile
import time
import wave

# --- character -> QEMU qcode ----------------------------------------------
BASE_KEYS = {
    " ": "spc", "\n": "ret", "\t": "tab",
    "-": "minus", "=": "equal", "[": "bracket_left", "]": "bracket_right",
    "\\": "backslash", ";": "semicolon", "'": "apostrophe",
    "`": "grave_accent", ",": "comma", ".": "dot", "/": "slash",
}
SHIFTED = {
    "!": "1", "@": "2", "#": "3", "$": "4", "%": "5", "^": "6", "&": "7",
    "*": "8", "(": "9", ")": "0", "_": "minus", "+": "equal",
    "{": "bracket_left", "}": "bracket_right", "|": "backslash",
    ":": "semicolon", '"': "apostrophe", "~": "grave_accent",
    "<": "comma", ">": "dot", "?": "slash",
}


def char_to_keys(ch):
    """Return the list of qcodes needed to type `ch`."""
    if ch.isalpha():
        return (["shift"] if ch.isupper() else []) + [ch.lower()]
    if ch.isdigit():
        return [ch]
    if ch in BASE_KEYS:
        return [BASE_KEYS[ch]]
    if ch in SHIFTED:
        return ["shift", SHIFTED[ch]]
    raise ValueError("cannot type %r" % ch)


class Ciel:
    def __init__(self, iso, mem=256, qmp_port=4455, serial=None, verbose=True,
                 vga="std", cpus=1):
        self.iso = iso
        self.mem = mem
        self.qmp_port = qmp_port
        self.tmp = tempfile.mkdtemp(prefix="cieltest-")
        self.serial_path = serial or os.path.join(self.tmp, "serial.log")
        self.proc = None
        self.sock = None
        self.file = None
        self.verbose = verbose
        self.vga = vga
        self.cpus = cpus
        self.demo_entered = False

    # -- lifecycle ---------------------------------------------------------
    def start(self, disks=(), *, virtio=None, extra=(), capture=None):
        cmd = [
            "qemu-system-i386",
            "-cdrom", self.iso,
            "-m", str(self.mem),
            "-smp", str(self.cpus),
            "-vga", self.vga,
            "-machine", "pc,pcspk-audiodev=ciel-audio",
            "-audiodev", f"wav,id=ciel-audio,path={capture}" if capture else "driver=none,id=ciel-audio",
            "-device", "AC97,audiodev=ciel-audio",
            "-display", "none",
            "-serial", "file:" + self.serial_path,
            "-qmp", "tcp:127.0.0.1:%d,server,nowait" % self.qmp_port,
            "-no-reboot",
        ]
        for index, image in enumerate(disks):
            cmd += ["-drive", f"file={image},format=raw,if=ide,index={index}"]
        if virtio:
            cmd += ["-drive", f"file={virtio},format=raw,if=virtio"]
        if disks or virtio:
            cmd += ["-boot", "d"]
        self.launch(cmd + list(extra))

    def launch(self, cmd, *, env=None, stdout=subprocess.DEVNULL):
        self.log("+ " + " ".join(cmd))
        self.proc = subprocess.Popen(cmd, stdout=stdout, env=env, stderr=subprocess.PIPE)
        deadline = time.time() + 15
        while time.time() < deadline:
            try:
                self.sock = socket.create_connection(("127.0.0.1", self.qmp_port))
                break
            except OSError:
                if self.proc.poll() is not None:
                    err = self.proc.stderr.read().decode(errors="replace")
                    raise RuntimeError("qemu exited immediately:\n" + err)
                time.sleep(0.2)
        else:
            raise RuntimeError("timed out connecting to QMP")
        self.file = self.sock.makefile("rw")
        self.file.readline()                      # greeting
        self.cmd("qmp_capabilities")

    def select_boot_mode(self, mode):
        # QMP accepts input before SeaBIOS finishes resetting the keyboard.
        # Send the keys inside the loader's three-second menu.
        time.sleep(0.65)
        if mode in ("vbe", "vbe800", "rgb565"):
            self.key({"vbe": "f2", "vbe800": "f3", "rgb565": "f7"}[mode])
            return
        for _ in range({"selftest": 1, "text": 2}[mode]):
            self.key("down")
        self.key("ret")

    def stop(self):
        try:
            if self.file:
                self.cmd("quit")
        except Exception:
            pass
        if self.proc:
            try:
                self.proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.proc.kill()

    def cleanup(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def log(self, msg):
        if self.verbose:
            print(msg, flush=True)

    # -- QMP ---------------------------------------------------------------
    def cmd(self, execute, **arguments):
        req = {"execute": execute}
        if arguments:
            req["arguments"] = arguments
        self.file.write(json.dumps(req) + "\n")
        self.file.flush()
        while True:
            line = self.file.readline()
            if not line:
                raise RuntimeError("QMP connection closed")
            msg = json.loads(line)
            if "event" in msg:
                continue
            if "error" in msg:
                raise RuntimeError("QMP error for %s: %s" % (execute, msg["error"]))
            return msg.get("return")

    # -- input -------------------------------------------------------------
    def key(self, *keys, hold=12):
        # QEMU delivers key events through a queue paced by hold-time, so a
        # large hold time throttles typing to a few characters per second.
        self.cmd("send-key",
                 keys=[{"type": "qcode", "data": k} for k in keys],
                 **{"hold-time": hold})
        time.sleep(0.02)

    def type(self, text, delay=0.01):
        for ch in text:
            self.key(*char_to_keys(ch))
            time.sleep(delay)

    def line(self, text, delay=0.01):
        """Type a command and press Enter."""
        self.type(text, delay)
        self.key("ret")
        time.sleep(0.25)

    def serial(self):
        try:
            with open(self.serial_path, encoding="utf-8", errors="replace") as f:
                return f.read()
        except FileNotFoundError:
            return ""

    def wait_for_serial(self, needle, timeout=30, start=0):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            log = self.serial()[start:]
            if "KERNEL PANIC" in log:
                raise AssertionError(log)
            if needle in log:
                return True
            # Boot scenarios use the public Live prompt, never an installed
            # profile. Exercise the same keyboard path as a real session.
            if not self.demo_entered and "[login] demo password prompt" in log and (
                    "text console ready" in needle or "desktop starting" in needle or
                    needle == "[mem ] desktop:"):
                self.demo_entered = True
                self.type("1234\n")
            time.sleep(0.1)
        return False

    def start_jobs(self, command, marker):
        """Return the PIDs created by this command, in spawn order."""
        start = len(self.serial())
        self.line(command)
        assert self.wait_for_serial(marker, start=start), self.serial()
        return re.findall(r"spawned pid (\d+)", self.serial()[start:])

    def kill_job(self, pid):
        start = len(self.serial())
        self.line(f"kill {pid}")
        assert self.wait_for_serial(f"killed pid {pid}\n", start=start), self.serial()

    def run_program(self, name, status=0, args=""):
        """Run one foreground probe and check its own exit, ignoring earlier jobs."""
        start = len(self.serial())
        base = "/system/bin" if name == "cat" else "/tests"
        self.line(f"run {base}/{name}.elf" + (" " + args if args else ""))
        deadline = time.monotonic() + 30
        while time.monotonic() < deadline:
            log = self.serial()[start:]
            assert "KERNEL PANIC" not in log, (name, log)
            result = re.search(r"ring 3 exit status (-?\d+)\n", log)
            if result:
                assert int(result[1]) == status, (name, log)
                return log
            time.sleep(0.1)
        raise AssertionError((name, self.serial()[start:]))


def start_menu(vm):
    def keys(marker, *sequence):
        start = len(vm.serial())
        for key in sequence:
            vm.key(*key.split("+"))
        assert vm.wait_for_serial(marker, 5, start), vm.serial()[start:]

    # Accessories is a direct child, not behind an extra Applications row.
    keys("'Archiver'", "f12", "home", "down", "down", "right", "ret")
    keys("closed window", "alt+f4")
    keys("'Find'", "meta_l+f")
    vm.type("help.txt")
    keys("'Text Editor'", "ret")
    keys("closed window", "alt+f4")
    keys("'Text Editor'", "f12", "home", "down", "right", "ret")
    keys("closed window", "alt+f4")
    keys("'Run'", "meta_l+r")
    vm.type("calc")
    keys("'Calculator'", "tab", "ret")
    keys("closed window", "alt+f4")
    keys("'Run'", "meta_l+r")
    keys("'Calculator'", "down", "ret")
    keys("closed window", "alt+f4")
    print("Start categories, Find, recent files, Run completion and history: OK")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--iso", default="build/ciel.iso")
    parser.add_argument("--probes", action="store_true", help="exercise the test ISO's GUI probes")
    parser.add_argument("--mem", type=int, default=8)
    args = parser.parse_args()
    vm = Ciel(args.iso, mem=args.mem, verbose=False)
    try:
        vm.start()
        assert vm.wait_for_serial("desktop starting"), vm.serial()
        start_menu(vm)
        vm.key("ctrl", "alt", "t")
        assert vm.wait_for_serial("[page] shell.elf"), vm.serial()

        # Run from a real terminal so the probes have a live parent window
        # and large writes must drain through the GUI console queue.
        if args.probes:
            for probe in ("gui_security", "surfaceprobe", "heaptest", "stream"):
                vm.run_program(probe)
            vm.start_jobs("run /tests/surfaceprobe.elf theme", "'Appearance'")
            start = len(vm.serial())
            vm.key("ctrl", "tab")
            vm.key("right")
            vm.key("ret")
            assert vm.wait_for_serial("ring 3 exit status 34\n", 10, start), vm.serial()[start:]
            print("Settings-only palette update and live libui repaint: OK")
            # Exercise the registered menu actions, not a hard-coded close
            # shortcut. Esc closes Properties without closing the app.
            start = len(vm.serial())
            vm.key("ctrl", "shift", "esc")
            assert vm.wait_for_serial("'Task Manager'", start=start), vm.serial()[start:]
            for key in ("ret", "esc", "tab", "tab", "tab", "tab", "f10", "ret"):
                vm.key(key)
            assert vm.wait_for_serial("closed window", start=start), vm.serial()[start:]
            assert vm.wait_for_serial("ring 3 exit status 0\n", start=start), vm.serial()[start:]
            start = len(vm.serial())
            vm.line("run /tests/activation.elf")
            assert vm.wait_for_serial("ring 3 exit status 29\n", start=start), vm.serial()[start:]

        # With no file, Edit, Find and Play must leave Esc free to close the app.
        for command, title, keys in (("view", "Image Viewer", ("ctrl", "e")),
                                     ("docview", "Document Viewer", ("ctrl", "f")),
                                     ("play", "Music Player", ("spc",))):
            start = len(vm.serial())
            vm.start_jobs(command, f"'{title}'")
            vm.key(*keys)
            vm.key("esc")
            assert vm.wait_for_serial("ring 3 exit status 0\n", 5, start), vm.serial()[start:]
            log = vm.serial()[start:]
            assert "'Brush'" not in log and "opened stereo PCM" not in log, log
        print(f"{args.mem} MiB desktop, console and empty viewers and player: OK")
    finally:
        vm.stop()
        vm.cleanup()
    if args.probes:
        documents(args.iso, args.mem)
        audio_layouts(args.iso, args.mem)
        files_and_music(args.iso, args.mem)


def portal(vm, title):
    start = len(vm.serial())
    vm.key(*(("ctrl", "shift", "s") if title == "Save as" else ("ctrl", "o")))
    assert vm.wait_for_serial(f"'{title}'", 5, start), vm.serial()[start:]
    assert "file_dialog.elf" in vm.serial()[start:]


def finish_portal(vm, name=None, cancel=False):
    if name:
        vm.type(name)
    start = len(vm.serial())
    vm.key("esc" if cancel else "ret")
    assert vm.wait_for_serial("exit file_dialog.elf:", 5, start), vm.serial()[start:]
    assert f"ring 3 exit status {int(cancel)}\n" in vm.serial()[start:]


def files_and_music(iso, mem):
    vm = Ciel(iso, mem=mem, verbose=False)
    try:
        vm.start()
        assert vm.wait_for_serial("[mem ] desktop:")
        vm.key("ctrl", "alt", "t")
        assert vm.wait_for_serial("[page] shell.elf")
        for text, name in (("alpha", "entry.ini"), ("beta", "second.txt")):
            vm.start_jobs(f"echo {text} > {name}", "ring 3 exit status 0\n")
        vm.key("meta_l", "e")
        assert vm.wait_for_serial("'File Explorer'")
        vm.key("end")
        vm.key("shift", "up")
        vm.key("ctrl", "c")
        vm.key("ctrl", "l")
        vm.line("/tmp")
        vm.key("ctrl", "v")
        vm.key("ctrl", "f")
        vm.line("entry.ini")
        vm.key("f2")
        vm.line("renamed")
        vm.key("esc")
        vm.key("ctrl", "f")
        vm.line("renamed.ini")
        vm.key("ret")
        assert vm.wait_for_serial("'Text Editor'", timeout=5), vm.serial()[-600:]
        vm.key("alt", "f4")
        assert vm.wait_for_serial("closed window")
        vm.key("esc")
        vm.key("end")
        vm.key("shift", "up")
        vm.key("ctrl", "x")
        vm.key("ctrl", "l")
        vm.line("/users/sammy/documents")
        vm.key("ctrl", "v")
        time.sleep(.3)
        start = len(vm.serial())
        vm.key("alt", "f4")
        assert vm.wait_for_serial("ring 3 exit status 0\n", start=start)
        vm.run_program("documents", status=71, args="files")
        vm.start_jobs("play", "'Music Player'")
        portal(vm, "Open files")
        vm.key("ctrl", "l")
        vm.line("/tests")
        # The fixtures also contain a lib directory; mark only audio rows.
        vm.key("down")
        vm.key("spc")
        vm.key("down")
        vm.key("spc")
        start = len(vm.serial())
        finish_portal(vm)
        for codec in ("flac", "mp3"):
            assert vm.wait_for_serial(f"lib{codec}.so.1", start=start, timeout=5), vm.serial()[start:]
        assert vm.wait_for_serial("opened stereo PCM", start=start)
        print("Files multi-copy, rename, text dispatch, move and Music Player picker: OK")
    finally:
        vm.stop()
        vm.cleanup()


def audio_layouts(iso, mem):
    vm = Ciel(iso, mem=mem, verbose=False)
    output = os.path.join(vm.tmp, "player.wav")
    try:
        vm.start(capture=output)
        assert vm.wait_for_serial("[mem ] desktop:")
        vm.key("ctrl", "alt", "t")
        assert vm.wait_for_serial("[page] shell.elf")
        # Keep both Terminal and Files open: compact mode must still have
        # enough headroom for the larger surface and a running decoder.
        vm.key("meta_l", "e")
        assert vm.wait_for_serial("'File Explorer'")
        vm.key("ctrl", "l")
        vm.key("ctrl", "a")
        vm.line("/apps/media_player.app/assets")
        vm.key("end")
        start = len(vm.serial())
        vm.key("ret")
        assert vm.wait_for_serial("opened stereo PCM", start=start), vm.serial()[start:]
        match = re.search(r"opened window (\d+) 'Music Player' \((\d+)x(\d+)\)", vm.serial()[start:])
        assert match, vm.serial()[start:]
        window, mini_w, mini_h = match.groups()
        time.sleep(.2)
        for expand in (True, False):
            pos = len(vm.serial())
            vm.key("ctrl", "m")
            marker = f"resized window {window} 'Music Player'"
            assert vm.wait_for_serial(marker, start=pos, timeout=4), vm.serial()[start:]
            size = re.search(rf"{marker} \((\d+)x(\d+)\)", vm.serial()[pos:])
            assert size, vm.serial()[pos:]
            if expand:
                assert int(size[2]) > int(mini_h)
                vm.key("ctrl", "i")
                vm.key("esc")  # Close Track info, not the player.
            else:
                assert size.groups() == (mini_w, mini_h)
            time.sleep(.15)
        time.sleep(2)  # Let the two-second scale drain to the capture device.
        vm.key("esc")
        assert vm.wait_for_serial(f"closed window {window} 'Music Player'", start=start)
        assert vm.serial()[start:].count("opened stereo PCM") == 1
        vm.stop()
        with wave.open(output, "rb") as wav:
            rate = wav.getframerate()
            samples = memoryview(wav.readframes(wav.getnframes())).cast("h")[::wav.getnchannels()]
            # The sample is a continuous square wave. Resampling can produce
            # zero crossings but must not introduce silence at either resize.
            active = [i for i, value in enumerate(samples) if abs(value) > 50]
            assert len(active) > rate * 1.8, len(active)
            assert max(b - a for a, b in zip(active, active[1:])) < rate // 100
        print("Music Player mini/library round trip on one continuous PCM stream: OK")
    finally:
        if vm.proc and vm.proc.poll() is None:
            vm.stop()
        vm.cleanup()


def documents(iso, mem):
    vm = Ciel(iso, mem=mem, verbose=False)
    try:
        vm.start()
        assert vm.wait_for_serial("desktop starting")
        vm.key("ctrl", "alt", "t")
        assert vm.wait_for_serial("opened window")
        vm.run_program("documents", args="create")
        for name in ("edit", "view"):
            start = len(vm.serial())
            vm.line(f"edit /tmp/{name}.txt")
            assert vm.wait_for_serial("Text Editor", start=start), vm.serial()[start:]
            if name == "view":
                vm.key("pgdn")
            vm.key("x")
            vm.key("ctrl", "z")
            vm.key("ctrl", "y")
            vm.key("ctrl", "s")
            time.sleep(0.5)  # Allow the editor to consume the queued keys before WM close.
            vm.key("alt", "f4")
            assert vm.wait_for_serial("ring 3 exit status 0\n", start=start), vm.serial()[start:]
        vm.run_program("documents")
        print(f"{mem} MiB editor undo/redo, full save and large read-only file: OK")
        external_edit(vm)
        editor_dialogs(vm)
        editor_unicode(vm)
        browse_image(vm)
    finally:
        vm.stop()
        vm.cleanup()


def editor_unicode(vm):
    vm.run_program("documents", args="unicode")
    start = len(vm.serial())
    vm.line("edit /tmp/unicode.txt")
    assert vm.wait_for_serial("'Text Editor'", start=start)
    vm.key("ctrl", "h")
    vm.type("uno")
    vm.key("tab")
    vm.type("double")
    vm.key("shift", "ret")
    vm.key("esc")
    vm.key("ctrl", "l")
    vm.line("2")
    for key in ("right", "backspace", "end", "ret", "x"):
        vm.key(key)
    vm.key("ctrl", "s")
    time.sleep(.3)
    vm.key("alt", "f4")
    assert vm.wait_for_serial("ring 3 exit status 0\n", 5, start), vm.serial()[start:]
    vm.run_program("documents", args="verify-unicode", status=74)
    print("Editor replace all, go to line, UTF-8 deletion and CRLF round trip: OK")


def external_edit(vm):
    def shortcut(*keys, marker):
        start = len(vm.serial())
        vm.key(*keys)
        assert vm.wait_for_serial(marker, start=start), vm.serial()[start:]

    def write_from_terminal(value):
        shortcut("ctrl", "alt", "t", marker="[page] shell.elf")
        vm.start_jobs(f"echo {value} > 0-change.txt", "ring 3 exit status 0\n")
        shortcut("alt", "f4", marker="closed window")

    shortcut("ctrl", "alt", "f", marker="File Explorer")
    write_from_terminal("original")
    # Files groups directories first. Only a live refresh puts the new
    # document at the end of this initially folders-only home.
    vm.key("end")
    shortcut("ret", marker="Text Editor")
    vm.key("x")
    write_from_terminal("external")
    vm.key("ctrl", "s")
    portal(vm, "Save as")
    finish_portal(vm)  # Confirm the suggested unused copy in Documents.
    time.sleep(.5)
    for _ in range(2):
        shortcut("alt", "f4", marker="closed window")
    start = len(vm.serial())
    vm.line("/tests/documents.elf conflict")
    assert vm.wait_for_serial("ring 3 exit status 69\n", start=start), vm.serial()[start:]
    print("Files live refresh and editor conflict recovery: OK")


def editor_dialogs(vm):
    vm.start_jobs("echo alpha > /tmp/original.txt", "ring 3 exit status 0\n")
    start = len(vm.serial())
    vm.line("edit")
    assert vm.wait_for_serial("'Text Editor'", start=start), vm.serial()[start:]
    vm.type("one two one")
    vm.key("ctrl", "f")
    vm.type("one")
    vm.key("ret")
    vm.key("ret")
    vm.key("esc")
    vm.type("three")
    start = len(vm.serial())
    vm.key("ctrl", "s")
    assert vm.wait_for_serial("'Save as'", 5, start), vm.serial()[start:]
    finish_portal(vm, "first.txt")
    vm.key("ctrl", "n")
    portal(vm, "Open file")
    vm.key("ctrl", "l")
    vm.line("/tmp")
    finish_portal(vm)
    vm.key("x")
    portal(vm, "Open file")
    finish_portal(vm, cancel=True)
    vm.key("alt", "f4")
    vm.key("esc")  # Keep the modified buffer.
    portal(vm, "Open file")
    finish_portal(vm)
    vm.key("esc")  # Don't discard the edit by reopening the same file.
    portal(vm, "Save as")
    finish_portal(vm, "result.md")
    vm.key("y")
    vm.key("ctrl", "s")
    portal(vm, "Save as")
    finish_portal(vm, "original.txt")
    # Change the destination *after* the editor has opened its confirmation.
    start = len(vm.serial())
    vm.key("ctrl", "alt", "t")
    assert vm.wait_for_serial("[page] shell.elf", start=start), vm.serial()[start:]
    vm.start_jobs("echo external > /tmp/original.txt", "ring 3 exit status 0\n")
    start = len(vm.serial())
    vm.key("alt", "f4")
    assert vm.wait_for_serial("closed window", start=start), vm.serial()[start:]
    vm.key("ctrl", "r")
    vm.key("z")
    vm.key("ctrl", "s")  # Failed replacement must not redirect subsequent saves.
    portal(vm, "Save as")
    finish_portal(vm, "replaced.txt")
    vm.key("w")
    portal(vm, "Save as")
    finish_portal(vm, "result.md")
    vm.key("ctrl", "r")
    start = len(vm.serial())
    vm.key("alt", "f4")
    assert vm.wait_for_serial("ring 3 exit status 0\n", 5, start), vm.serial()[start:]
    vm.run_program("documents", status=72, args="picker")
    print("Editor open, unsaved close cancellation, Save as and replacement race: OK")


def browse_image(vm):
    vm.run_program("documents", status=73, args="short-bmp")
    start = len(vm.serial())
    vm.key("meta_l", "e")
    assert vm.wait_for_serial("'File Explorer'", start=start), vm.serial()[start:]
    vm.key("ctrl", "l")
    vm.key("ctrl", "a")
    vm.line("/apps/image_viewer.app/assets")
    # A selection loads the decoder, but not a separate viewer window.
    assert vm.wait_for_serial("libbmp.so.1 read-only pages", start=start), vm.serial()[start:]
    assert "'Image Viewer'" not in vm.serial()[start:]
    vm.key("ctrl", "f")
    vm.line("BMP")
    vm.key("ret")
    assert vm.wait_for_serial("'Image Viewer'", start=start), vm.serial()[start:]
    portal(vm, "Open file")
    vm.key("ctrl", "l")
    vm.line("/apps/media_player.app/assets")
    start = len(vm.serial())
    finish_portal(vm)
    assert vm.wait_for_serial("libcielstb.so.1 read-only pages", 5, start), vm.serial()[start:]
    portal(vm, "Open file")
    vm.key("ctrl", "l")
    vm.line("/tmp")
    start = len(vm.serial())
    finish_portal(vm)
    assert vm.wait_for_serial("libbmp.so.1 read-only pages", 5, start), vm.serial()[start:]
    start = len(vm.serial())
    vm.key("f5")  # A failed switch must retain the JPEG path.
    assert vm.wait_for_serial("libcielstb.so.1 read-only pages", 5, start), vm.serial()[start:]
    vm.key("esc")
    assert vm.wait_for_serial("closed window", start=start), vm.serial()[start:]
    start = len(vm.serial())
    vm.key("esc")  # Clear the filter.
    vm.key("f10")
    vm.key("up")  # File > Close
    vm.key("ret")
    assert vm.wait_for_serial("closed window", start=start), vm.serial()[start:]
    print("Files preview and viewer picker, failed BMP switch and JPEG reload: OK")

    # With the terminal open, the full 1024x512 buffer would leave too
    # little room for a second frame on the compact desktop.
    vm.start_jobs("view /tests/rows.png", "'Image Viewer'")
    vm.key("1")
    time.sleep(.35)
    vm.key("equal")
    time.sleep(.35)
    start = len(vm.serial())
    vm.key("f10")
    vm.key("left")  # Go > Previous image: dot.webp
    vm.key("ret")
    assert vm.wait_for_serial("libwebp.so.1 read-only pages", 5, start), vm.serial()[start:]
    start = len(vm.serial())
    vm.key("ctrl", "e")
    assert vm.wait_for_serial("'Brush'", 5, start), vm.serial()[start:]
    assert "libwebp.so.1 read-only pages" in vm.serial()[start:]
    for key in [("alt", "f4"), ("esc",)]:
        start = len(vm.serial())
        vm.key(*key)
        assert vm.wait_for_serial("exit main.elf:", 5, start), vm.serial()[start:]
    print("Viewer zoom, Go menu and opening the selected WebP in Brush: OK")


if __name__ == "__main__":
    main()
