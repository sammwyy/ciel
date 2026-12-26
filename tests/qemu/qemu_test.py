#!/usr/bin/env python3
"""Automated Ciel boot/GUI test driver.

Boots the ISO in a headless QEMU, drives it through the QMP monitor
(keystrokes, mouse, screenshots) and checks the serial log, so the desktop
can be exercised without a human at the keyboard.

    tests/qemu/qemu_test.py --iso build/ciel.iso            run the full scenario
    tests/qemu/qemu_test.py --shots-dir /tmp/shots          keep the screenshots
    tests/qemu/qemu_test.py --interactive 20                boot and idle, taking
                                                       one screenshot per second
"""

import argparse
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import screen_ocr  # noqa: E402  (same directory)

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


# Start-menu placement of each GUI program: (category, display name), as
# declared by apps/<program>/manifest.app.
MENU_APPS = {
    "about": ("System", "About Ciel"),
    "calculator": ("Accessories", "Calculator"),
    "control_panel": ("System", "Settings"),
    "editor": ("Accessories", "Text Editor"),
    "explorer": ("System", "Files"),
    "image_viewer": ("Multimedia", "Image Viewer"),
    "media_player": ("Multimedia", "Media Player"),
    "sysinfo": ("System", "System Information"),
    "taskmgr": ("System", "Task Manager"),
    "terminal": ("System", "Terminal"),
}
MENU_SUBMENU_X = 168  # the submenu column starts right of the categories


def menu_find(vm, program, path=None):
    """Open the start menu on `program`'s category and return the screen
    position of its entry in the submenu, or None."""
    category, name = MENU_APPS[program]
    path = path or os.path.join(vm.tmp, "menu.png")
    vm.key("ctrl", "esc")
    time.sleep(0.4)
    vm.screenshot(path)
    # Search only inside the menu columns: desktop shortcut labels can show
    # the same words in light-on-dark text elsewhere on the screen.
    screen = Screen(path)
    height = screen.size[1]
    cats = screen.find(category, region=(0, 0, MENU_SUBMENU_X, height))
    if not cats:
        return None
    # Two moves inside the row always produce a hover event, even if the
    # pointer was already resting on this category.
    vm.mouse_move(cats[0][0] + 60, cats[0][1] + 6)
    vm.mouse_move(cats[0][0] + 10, cats[0][1] + 6)
    time.sleep(0.3)
    vm.screenshot(path)
    hits = Screen(path).find(name, region=(MENU_SUBMENU_X, 0,
                                           MENU_SUBMENU_X + 240, height))
    return hits[0] if hits else None


def menu_launch(vm, program):
    """Click `program` in the start menu; True when its entry was found."""
    hit = menu_find(vm, program)
    if hit:
        vm.mouse_click(hit[0] + 20, hit[1] + 6)
    return hit is not None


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
        self.cursor = None
        self.vga = vga
        self.cpus = cpus

    # -- lifecycle ---------------------------------------------------------
    def start(self):
        cmd = [
            "qemu-system-i386",
            "-cdrom", self.iso,
            "-m", str(self.mem),
            "-smp", str(self.cpus),
            "-vga", self.vga,
            "-machine", "pc,pcspk-audiodev=ciel-audio",
            "-audiodev", "driver=none,id=ciel-audio",
            "-device", "AC97,audiodev=ciel-audio",
            "-display", "none",
            "-serial", "file:" + self.serial_path,
            "-qmp", "tcp:127.0.0.1:%d,server,nowait" % self.qmp_port,
            "-no-reboot",
        ]
        self.log("+ " + " ".join(cmd))
        self.proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL,
                                     stderr=subprocess.PIPE)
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

    # Ciel drives a relative PS/2 mouse, so absolute events are not
    # delivered: moves are sent as bounded relative steps and the harness
    # keeps track of where the guest cursor ended up.
    def _rel(self, dx, dy):
        events = []
        if dx:
            events.append({"type": "rel", "data": {"axis": "x", "value": dx}})
        if dy:
            events.append({"type": "rel", "data": {"axis": "y", "value": dy}})
        if events:
            self.cmd("input-send-event", events=events)
            time.sleep(0.02)

    def mouse_home(self):
        """Push the cursor into the top left corner, where it clamps."""
        for _ in range(8):
            self._rel(-200, -200)
        self.cursor = [0, 0]

    def mouse_move(self, x, y):
        if self.cursor is None:
            self.mouse_home()
        while self.cursor != [x, y]:
            dx = max(-200, min(200, x - self.cursor[0]))
            dy = max(-200, min(200, y - self.cursor[1]))
            self._rel(dx, dy)
            self.cursor[0] += dx
            self.cursor[1] += dy
        time.sleep(0.05)

    def mouse_button(self, down, button="left"):
        self.cmd("input-send-event", events=[
            {"type": "btn", "data": {"down": down, "button": button}}])
        time.sleep(0.08)

    def mouse_click(self, x, y, button="left"):
        self.mouse_move(x, y)
        self.mouse_button(True, button)
        self.mouse_button(False, button)
        time.sleep(0.2)

    def mouse_drag(self, x0, y0, x1, y1):
        self.mouse_move(x0, y0)
        self.mouse_button(True)
        steps = 6
        for i in range(1, steps + 1):
            self.mouse_move(x0 + (x1 - x0) * i // steps,
                            y0 + (y1 - y0) * i // steps)
        self.mouse_button(False)
        time.sleep(0.2)

    # -- output ------------------------------------------------------------
    def screenshot(self, path):
        """Capture the screen; converts to PNG when Pillow is available."""
        ppm = os.path.join(self.tmp, "shot.ppm")
        self.cmd("screendump", filename=ppm)
        for _ in range(50):
            if os.path.exists(ppm) and os.path.getsize(ppm) > 1000:
                break
            time.sleep(0.05)
        if path.endswith(".png"):
            try:
                from PIL import Image
                Image.open(ppm).save(path)
            except ImportError:
                shutil.copy(ppm, path[:-4] + ".ppm")
                return path[:-4] + ".ppm"
        else:
            shutil.copy(ppm, path)
        os.remove(ppm)
        return path

    def serial(self):
        try:
            with open(self.serial_path, "rb") as f:
                return f.read().decode("utf-8", errors="replace")
        except FileNotFoundError:
            return ""

    def wait_for_serial(self, needle, timeout=30):
        deadline = time.time() + timeout
        while time.time() < deadline:
            if needle in self.serial():
                return True
            time.sleep(0.25)
        return False

# --------------------------------------------------------------------------
# Acceptance scenario
# --------------------------------------------------------------------------

class Checker:
    def __init__(self):
        self.failures = []
        self.checks = 0

    def check(self, condition, description, detail=""):
        self.checks += 1
        print("  [%s] %s" % ("PASS" if condition else "FAIL", description),
              flush=True)
        if not condition:
            if detail:
                print("         " + detail.replace("\n", "\n         "),
                      flush=True)
            self.failures.append(description)
        return bool(condition)


class Screen:
    """A captured frame that can be asked what text it shows."""

    def __init__(self, path):
        from PIL import Image
        self.path = path
        self.image = Image.open(path).convert("RGB")

    @property
    def size(self):
        return self.image.size

    def find(self, text, **kwargs):
        return screen_ocr.find_text(self.image, text, **kwargs)

    def has(self, text, **kwargs):
        return len(self.find(text, **kwargs)) > 0

    def missing(self, text, **kwargs):
        return len(self.find(text, **kwargs)) == 0

    def crop_text(self, box):
        return self.image.crop(box)


def run_scenario(iso, shots_dir):
    os.makedirs(shots_dir, exist_ok=True)
    vm = Ciel(iso, serial=os.path.join(shots_dir, "serial.log"), verbose=False)
    c = Checker()

    def shot(name, contains=None):
        path = os.path.join(shots_dir, name + ".png")
        for _ in range(8 if contains else 1):
            time.sleep(0.55)
            vm.screenshot(path)
            screen = Screen(path)
            if contains is None or screen.has(contains):
                return screen
        return screen

    try:
        vm.start()
        c.check(vm.wait_for_serial("userland: imported ",
                                    timeout=30), "boot imports only ring-3 programs")
        c.check(vm.wait_for_serial("desktop starting", timeout=30),
                "desktop starts without native apps")
        log = vm.serial()
        c.check("native app(s)" not in log, "no native app loader runs")
        desk = shot("desktop")
        c.check(desk.size == (1024, 768), "desktop renders at 1024x768")
        c.check(desk.has("Start"), "taskbar remains available")

        vm.key("ctrl", "esc")
        menu = shot("programs")
        for label in ("Accessories", "Multimedia", "System", "Calculator",
                      "Text Editor", "Task Manager", "Restart", "Shut Down"):
            c.check(menu.has(label), "start menu shows " + label)
        c.check(menu.missing("terminal.elf"),
                "start menu shows manifest names, not file names")
        vm.key("esc")
        desk = shot("desktop-icons")
        for label in ("Files", "Terminal", "Settings"):
            c.check(desk.has(label), "desktop shortcut " + label)

        if c.check(menu_launch(vm, "terminal"), "ring-3 executable is selectable"):
            c.check(vm.wait_for_serial("opened window 1 'Terminal'", timeout=15),
                    "terminal opens from an isolated process")
            terminal = shot("terminal")
            c.check(terminal.has("ciel:/"), "terminal draws its own prompt")
            vm.line("ls /")
            c.check(shot("terminal-ls").has("README.txt"), "directory enumeration")
            vm.line("echo orange > /users/sammy/note.txt")
            vm.line("cat /users/sammy/note.txt")
            c.check(shot("terminal-cat").has("orange"), "writable file descriptor")
            vm.line("run /apps/gui_security.elf")
            c.check(shot("gui-security").has("GUI handles and files isolated"),
                    "GUI handles and child controls are process-scoped")
            vm.line("run /apps/echo.elf")
            c.check(shot("child-prompt").has("ring3: type a line"),
                    "child stdout reaches the GUI terminal")
            vm.line("guest input")
            c.check(shot("child-output").has("ring3 echo: guest input"),
                    "child stdin and stdout work through the terminal")
            vm.line("run /apps/stream.elf")
            c.check(shot("stream-output").has("stream complete"),
                    "backpressure lets large child output finish")
            vm.line("run /apps/spin.elf")
            vm.key("ctrl", "c")
            c.check(vm.wait_for_serial("[proc] killed pid", timeout=15),
                    "Ctrl+C kills a spinning child")
            vm.line("echo still responsive")
            c.check(shot("after-spinning-child").has("still responsive"),
                    "desktop terminal survives a CPU-bound child")
            vm.line("edit /users/sammy/note.txt")
            c.check(vm.wait_for_serial("opened window 2 'Text Editor'",
                                       timeout=15), "editor is another process")
            c.check(shot("editor").has("orange"), "editor reads the file")
            vm.type("blue")
            c.check(shot("editor-typed", contains="blue").has("blue"),
                    "editor processes typed input")
            vm.key("ctrl", "s")
            editor_save = shot("editor-save")
            c.check(editor_save.has("note.txt") and editor_save.has("bytes"),
                    "editor updates its file status after saving")
            vm.key("alt", "f4")
            c.check(vm.wait_for_serial("closed window 2 'Text Editor'",
                                       timeout=15), "window close reaches the process")
            vm.line("cat /users/sammy/note.txt")
            c.check(shot("terminal-readback", contains="blue").has("blue"),
                    "saved data is visible")
            vm.key("alt", "f4")
            c.check(vm.wait_for_serial("closed window 1 'Terminal'",
                                       timeout=15), "terminal exits after close")

        if c.check(menu_launch(vm, "explorer"), "file explorer listed in the menu"):
            c.check(vm.wait_for_serial("opened window 3 'File Explorer'",
                                       timeout=15), "explorer opens in ring 3")
            explorer = shot("explorer")
            c.check(explorer.has("/users/sammy") and
                    explorer.has("Home Folder"),
                    "explorer opens in the original home-folder layout")
            vm.key("alt", "f4")
        if c.check(menu_launch(vm, "calculator"), "calculator listed in the menu"):
            c.check(vm.wait_for_serial("opened window 4 'Calculator'", timeout=15),
                    "calculator opens in ring 3")
            vm.type("2+3*4")
            vm.key("ret")
            calc = shot("calculator")
            c.check(any(62 <= x <= 334 and 72 <= y <= 110
                        for x, y in calc.find("14")),
                    "calculator evaluates arithmetic in userspace")
            vm.key("alt", "f4")
        if c.check(menu_launch(vm, "sysinfo"), "system information listed in the menu"):
            c.check(vm.wait_for_serial("opened window 5 'System Information'",
                                       timeout=15), "sysinfo opens in ring 3")
            info = shot("sysinfo")
            c.check(info.has("RAM total") and info.has("CPU"),
                    "system information comes through a validated syscall")
            vm.key("alt", "f4")
        if c.check(menu_launch(vm, "control_panel"), "control panel listed in the menu"):
            c.check(vm.wait_for_serial("opened window 6 'Control Panel'",
                                       timeout=15), "settings app opens in ring 3")
            vm.type("2")
            c.check(shot("keyboard-es", contains="Spanish").has("Spanish"),
                    "userspace can configure keyboard through ioctl")
            vm.type("1")
            c.check(shot("keyboard-us", contains="English").has("English"),
                    "keyboard setting can be restored")
            vm.key("alt", "f4")
        if c.check(menu_launch(vm, "image_viewer"), "image viewer listed in the menu"):
            c.check(vm.wait_for_serial("opened window 7 'Image Viewer'",
                                       timeout=15), "image viewer runs in ring 3")
            viewer = shot("image-viewer", contains="BMP 24/32-bit")
            c.check(viewer.has("BMP 24/32-bit"),
                    "userspace decoder loads the BMP resource")
            c.check(viewer.image.getpixel((180, 120)) !=
                    viewer.image.getpixel((60, 120)),
                    "copied pixel surface composites into the window")
            vm.key("alt", "f4")
        if c.check(menu_launch(vm, "media_player"), "media player listed in the menu"):
            c.check(vm.wait_for_serial("opened window 8 'Media Player'",
                                       timeout=15), "media player opens in ring 3")
            c.check(vm.wait_for_serial("opened stereo PCM at 22050 Hz",
                                       timeout=15), "WAV player acquires the PCM device")
            player = shot("media-player")
            c.check(player.has("PCM WAV") and not player.has("unavailable"),
                    "userspace WAV decoder streams to the audio driver")
            vm.key("r")
            vm.key("spc")
            c.check(shot("media-pause", contains="Paused").has("Paused"),
                    "player can pause PCM playback through its handle")
            vm.key("alt", "f4")
        vm.key("ctrl", "esc")
        after = shot("desktop-after-process")
        c.check(after.has("Accessories"), "desktop accepts input after client exits")
        c.check("KERNEL PANIC" not in vm.serial(), "no kernel panic")
    finally:
        vm.stop()
        vm.cleanup()

    print("\n%d checks, %d failures" % (c.checks, len(c.failures)))
    return 0 if not c.failures else 1


def run_interactive(iso, seconds, shots_dir):
    os.makedirs(shots_dir, exist_ok=True)
    vm = Ciel(iso, serial=os.path.join(shots_dir, "serial.log"))
    try:
        vm.start()
        for i in range(seconds):
            time.sleep(1)
            vm.screenshot(os.path.join(shots_dir, "t%02d.png" % i))
        print(vm.serial())
    finally:
        vm.stop()
        vm.cleanup()
    return 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--iso", default="build/ciel.iso")
    ap.add_argument("--shots-dir", default="build/test-shots")
    ap.add_argument("--interactive", type=int, default=0,
                    help="boot and screenshot once per second for N seconds")
    args = ap.parse_args()

    if not os.path.exists(args.iso):
        print("%s not found; run make first" % args.iso, file=sys.stderr)
        return 2
    if args.interactive:
        return run_interactive(args.iso, args.interactive, args.shots_dir)
    return run_scenario(args.iso, args.shots_dir)


if __name__ == "__main__":
    sys.exit(main())
