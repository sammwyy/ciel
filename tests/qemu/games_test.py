"""Launch each game from Start and exercise controls, PCM and libui menus."""
from pathlib import Path
import sys
import time
import wave

from qemu_test import Ciel
from tray_test import TABLET, click


GAMES = ("Boxshift", "Brickwave", "Chess", "FreeCell", "Klondike", "Mahjong",
         "Minefield", "Snake", "Snowfall", "Spider")


def open_game(vm, name, shot=None):
    start = len(vm.serial())
    for k in ("f12", "home", "down", "down", "down", "right"):
        vm.key(k)
        time.sleep(.065)
    if shot:
        shot("menu")
    for _ in range(GAMES.index(name)):
        vm.key("down")
        time.sleep(.065)
    vm.key("ret")
    assert vm.wait_for_serial(f"'{name}'", 5, start), vm.serial()[start:]
    time.sleep(.35)
    return start


def multitask(iso):
    vm = Ciel(iso, mem=32, verbose=False)
    try:
        vm.start()
        assert vm.wait_for_serial("desktop starting")
        time.sleep(.4)
        for name in ("Boxshift", "Minefield", "Mahjong", "Klondike", "Spider", "FreeCell", "Chess"):
            open_game(vm, name)
        vm.key("ctrl", "shift", "esc")
        assert vm.wait_for_serial("'Task Manager'", 5)
        for name in ("Snake", "Brickwave", "Snowfall"):
            open_game(vm, name)
        # Exercise another growth boundary, a non-last window close and
        # Show Desktop's full stacking order, not just the first 32 entries.
        for _ in range(24):
            start = len(vm.serial())
            vm.key("meta_l", "e")
            assert vm.wait_for_serial("'File Explorer'", 5, start), vm.serial()[start:]
        assert "closed window" not in vm.serial()
        start = len(vm.serial())
        vm.key("ctrl", "shift", "esc")
        assert vm.wait_for_serial("activated window", 5, start)
        vm.key("meta_l", "d")
        time.sleep(.2)
        vm.key("meta_l", "d")
        time.sleep(.2)
        vm.key("alt", "f4")
        assert vm.wait_for_serial("ring 3 exit status 0", 5, start), vm.serial()[start:]
        assert "'Task Manager'" in vm.serial()[start:].split("closed window")[-1]
        start = len(vm.serial())
        vm.key("ctrl", "shift", "esc")
        assert vm.wait_for_serial("'Task Manager'", 5, start)
        assert "opened window" in vm.serial()[start:]
        print("35 simultaneous windows, restore and reopen (32 MiB): OK")
    finally:
        vm.stop()
        vm.cleanup()


def boards(iso, sound):
    vm = Ciel(iso, mem=8, verbose=False)
    wav = Path(vm.tmp) / "boards.wav"
    opened = "opened stereo PCM at 22050 Hz"

    def field(shot=None):
        # Ciel composites the pointer into screendumps. Park it off the board.
        vm.cmd("input-send-event", events=[{"type": "abs", "data": {
            "axis": "x", "value": 30800}}])
        time.sleep(.4)
        path = Path(vm.tmp) / "field.ppm"
        vm.cmd("screendump", filename=str(path))
        if sound and shot and "--shots" in sys.argv:
            from PIL import Image
            Image.open(path).save(Path("build") / f"game-{shot.lower()}.png")
        data = path.read_bytes().split(b"\n", 3)[3]
        return b"".join(data[y*2400+150:y*2400+1974] for y in range(86, 470))

    try:
        if sound:
            vm.start(extra=TABLET, capture=str(wav))
        else:
            vm.launch(["qemu-system-i386", "-cdrom", iso, "-m", "8", "-display", "none",
                       *TABLET, "-serial", "file:"+vm.serial_path, "-qmp",
                       f"tcp:127.0.0.1:{vm.qmp_port},server,nowait", "-no-reboot"])
        assert vm.wait_for_serial("desktop starting")
        time.sleep(.45)
        for name in ("Boxshift", "Chess", "FreeCell", "Klondike", "Mahjong", "Minefield", "Spider"):
            start = open_game(vm, name)
            before = field()
            if name == "Boxshift":
                vm.key("right")
            elif name == "Chess":
                click(vm, 302, 388)  # e2-e4
                click(vm, 302, 300)
            elif name == "FreeCell":
                click(vm, 88, 334)
                click(vm, 88, 128)
            elif name == "Mahjong":
                vm.key("s")
            elif name == "Minefield":
                click(vm, 224, 167, "right")
                click(vm, 350, 299)
            else:
                click(vm, 88, 128)  # Draw or deal.
            assert field(name) != before, f"{name}: board did not change"
            assert (opened in vm.serial()[start:]) == sound, f"{name}: unexpected PCM state"
            if name != "Minefield":
                vm.key("u")
                assert field() == before, f"{name}: undo did not restore board"
            if name == "Boxshift":
                vm.key("m")
                for k in ("f10", "right", "down", "ret"):
                    time.sleep(.08)
                    vm.key(k)
                time.sleep(.15)
                silent = len(vm.serial())
                vm.key("right")
                still = field()
                assert still != before and still == field()
                assert opened not in vm.serial()[silent:], "muted move opened PCM"
            vm.key("alt", "f4")
            assert vm.wait_for_serial("ring 3 exit status 0", 5, start), vm.serial()[start:]
        vm.stop()
        if sound:
            with wave.open(str(wav)) as f:
                samples = memoryview(f.readframes(f.getnframes())).cast("h")
                assert max(samples) > 500 and min(samples) < -500
        print("Seven independent board games, moves, mute and undo (8 MiB, %s): OK" %
              ("AC97" if sound else "no sound device"))
    finally:
        if vm.proc and vm.proc.poll() is None:
            vm.stop()
        vm.cleanup()


def run(iso, sound):
    vm = Ciel(iso, mem=8, verbose=False)
    wav = Path(vm.tmp) / "games.wav"
    opened = "opened stereo PCM at 22050 Hz"

    def keys(*codes):
        for code in codes:
            vm.key(code)
            time.sleep(.065)

    def shot(name):
        if "--shots" in sys.argv and sound:
            from PIL import Image
            path = Path(vm.tmp) / "screen.ppm"
            time.sleep(.16)
            vm.cmd("screendump", filename=str(path))
            Image.open(path).save(Path("build") / f"game-{name}.png")

    def board():
        # Compare just the play area, excluding the taskbar clock and the
        # shell's transient "Starting ..." notification below the window.
        path = Path(vm.tmp) / "board.ppm"
        vm.cmd("screendump", filename=str(path))
        header, size, depth, data = path.read_bytes().split(b"\n", 3)
        assert (header, size, depth) == (b"P6", b"800 600", b"255")
        return data[95*2400:430*2400]

    def send(key, down):
        vm.cmd("input-send-event", events=[{"type": "key", "data": {
            "down": down, "key": {"type": "qcode", "data": key}}}])

    try:
        if sound:
            vm.start(capture=str(wav))
        else:
            vm.launch(["qemu-system-i386", "-cdrom", iso, "-m", "8", "-display", "none",
                       "-device", "piix3-usb-uhci,id=host", "-device", "usb-kbd,bus=host.0",
                       "-serial", "file:"+vm.serial_path, "-qmp",
                       f"tcp:127.0.0.1:{vm.qmp_port},server,nowait", "-no-reboot"])
        assert vm.wait_for_serial("desktop starting"), vm.serial()
        if not sound:
            assert "boot keyboard ready" in vm.serial(), vm.serial()
        time.sleep(.5)
        for name in ("Brickwave", "Snake", "Snowfall"):
            command = name.lower()
            start = open_game(vm, name, shot if name == "Brickwave" else None)
            shot(command)
            keys("ret")
            if sound:
                assert vm.wait_for_serial(opened, 4, start), vm.serial()[start:]
            if command == "snowfall":
                # Holding Down and Left through a landing must not drag the
                # next piece away from spawn. A new press should still move it.
                send("left", True)
                send("down", True)
                time.sleep(1.02)
                spawn = board()[:70*2400]
                time.sleep(.25)
                assert spawn == board()[:70*2400], "held directions leaked past landing"
                send("down", False)
                send("left", False)
                keys("right")
                assert spawn != board()[:70*2400], "new input was ignored at spawn"
                send("spc", True)
                time.sleep(.21)
                dropped = board()[-100*2400:]
                time.sleep(.55)
                send("spc", False)
                assert dropped == board()[-100*2400:], "held Space dropped more than one piece"
                keys("left", "left", "left", "spc", "right", "right", "up", "spc", "spc")
            elif command == "brickwave":
                # Hold briefly, well below the PS/2 typematic delay.
                send("left", True)
                time.sleep(.1)
                moving = board()
                time.sleep(.14)
                send("left", False)
                time.sleep(.09)
                stopped = board()
                assert moving != stopped, "keyboard movement stalled before repeat"
                time.sleep(.14)
                assert stopped == board(), "paddle moved after key release"
                keys("spc", "right")
            time.sleep(.85)
            shot(command+"-play")
            if command == "brickwave":
                keys("p")
                time.sleep(.15)
                # Compare the brick rows, not the moving ball or the serve text.
                bricks = board()[18*2400:141*2400]
                vm.key("alt", "f4")
                assert vm.wait_for_serial("ring 3 exit status 0", 5, start), vm.serial()[start:]
                start = open_game(vm, name)
                shot("brickwave-resume")
                keys("ret")
                time.sleep(.2)
                assert board()[18*2400:141*2400] == bricks, "checkpoint lost brick progress"
            keys("f10", "right")
            shot("options")
            keys("down", "down", "down", "ret", "left", "tab", "right")
            shot("volume")
            # Closing Volume resumes the stream. A slow guest can still be
            # processing that key when the pause/resume measurement starts.
            volume = len(vm.serial())
            keys("ret")
            if sound:
                assert vm.wait_for_serial(opened, 4, volume), (name, vm.serial()[volume:])
            keys("p")
            shot(command+"-pause")
            start = len(vm.serial())
            keys("p")
            if sound:
                assert vm.wait_for_serial(opened, 4, start), (name, vm.serial()[start:])
            keys("m", "m", "f2")
            if command == "brickwave":
                keys("up", "ret")
            time.sleep(.45)
            if sound:
                assert vm.serial()[start:].count(opened) == 3, (name, vm.serial()[start:])
            else:
                assert opened not in vm.serial(), vm.serial()
            vm.key("alt", "f4")
            assert vm.wait_for_serial("ring 3 exit status 0", 5, start), vm.serial()[start:]
        vm.stop()
        if sound:
            with wave.open(str(wav)) as f:
                samples = memoryview(f.readframes(f.getnframes())).cast("h")
                assert f.getnframes() > f.getframerate()*3
                assert max(samples) > 500 and min(samples) < -500
        print("Games: menu, gameplay, pause, mute, restart and exit (8 MiB, %s): OK" %
              ("PS/2, AC97" if sound else "USB keyboard, no sound device"))
    finally:
        if vm.proc and vm.proc.poll() is None:
            vm.stop()
        vm.cleanup()


if __name__ == "__main__":
    multitask(sys.argv[1])
    for audio in (True, False):
        run(sys.argv[1], audio)
        boards(sys.argv[1], audio)
