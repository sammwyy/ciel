"""Optional headless VirtualBox smoke test. Use only new diskless test VMs."""
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import time
import uuid


def smoke(adapter, root, iso, memory=8):
    name = f"ciel-{adapter}-{uuid.uuid4().hex[:10]}"
    log = root / f"{adapter}-{memory}.log"
    env = dict(os.environ, VBOX_USER_HOME=str(root))

    def manage(*args):
        subprocess.run([os.getenv("VBOXMANAGE", "VBoxManage"), *args], check=True, env=env)

    manage("createvm", "--name", name, "--basefolder", str(root), "--register")
    manage("modifyvm", name, "--memory", str(memory), "--vram", "16", "--graphicscontroller", adapter,
           "--nic1", "none", "--boot1", "dvd", "--uart1", "0x3f8", "4",
           "--uartmode1", "file", str(log))
    manage("storagectl", name, "--name", "IDE", "--add", "ide")
    manage("storageattach", name, "--storagectl", "IDE", "--port", "1", "--device", "0",
           "--type", "dvddrive", "--medium", str(iso))
    manage("startvm", name, "--type", "headless")
    try:
        for marker in ("[login] demo password prompt", "[mem ] desktop:", "'Task Manager'"):
            for _ in range(200):
                if log.exists() and marker in log.read_text(errors="replace"):
                    break
                time.sleep(.1)
            else:
                raise AssertionError(f"{adapter}: missing {marker}, see {log}")
            if marker.startswith("[login]"):
                manage("controlvm", name, "keyboardputscancode", "02", "82", "03", "83",
                       "04", "84", "05", "85", "1c", "9c")
            elif marker == "[mem ] desktop:":
                manage("controlvm", name, "keyboardputscancode", "1d", "2a", "01", "81", "aa", "9d")
        sizes = [(753, 509), (800, 600)] if memory == 8 else [(1280, 720), (1173, 731), (1600, 900)]
        for width, height in sizes:
            manage("controlvm", name, "setvideomodehint", str(width), str(height), "32")
            for _ in range(60):
                if f"applied {width}x{height}x32" in log.read_text(errors="replace"):
                    break
                time.sleep(.1)
            else:
                raise AssertionError(f"{adapter}: no switch to {width}x{height}, see {log}")
            time.sleep(.4)
            shot = root / f"{adapter}-{width}x{height}.png"
            manage("controlvm", name, "screenshotpng", str(shot))
            assert struct.unpack_from(">II", shot.read_bytes(), 16) == (width, height), shot
        serial = log.read_text(errors="replace")
        initial = "800x600" if memory == 8 else "1024x768"
        assert f"{initial}x32 back buffer" in serial, log
        if adapter != "vmsvga":
            assert "damage ring enabled" in serial and "returning to DISPI" not in serial, log
        for line in serial.splitlines():
            if line.startswith(("[vbva]", "[svga]", "[gfx ]", "[mem ] desktop:")):
                print(adapter, line)
    finally:
        manage("controlvm", name, "poweroff")


if __name__ == "__main__":
    folder = Path(tempfile.mkdtemp(prefix="vbox-display-", dir="build")).resolve()
    print(f"Logs and screenshots: {folder}")
    for device in ("vboxvga", "vboxsvga", "vmsvga"):
        smoke(device, folder, Path("build/ciel.iso").resolve(strict=True))
        smoke(device, folder, Path("build/ciel.iso").resolve(strict=True), 32)
