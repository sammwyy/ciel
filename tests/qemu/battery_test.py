"""Exercise the real AML module with a QEMU-injected SSDT, without iasl."""

from pathlib import Path
import struct
import sys

from qemu_test import Ciel
from tray_test import TABLET, click


def block(op, body):
    # AML PkgLength includes the length bytes themselves.
    n = len(body) + 2
    return op + bytes([0x40 | (n & 15), n >> 4]) + body


def package(*values):
    return block(b"\x12", bytes([len(values)]) +
                 b"".join(b"\x0c" + struct.pack("<I", v) for v in values))


def device(name, hid, body):
    return block(b"\x5b\x82", name + b"\x08_HID" + hid + body)


def table(level, online, recover=False):
    # _BST returns a package from a method. In the recovery case the
    # adapter switches online after the first poll.
    bst = package(2 if online else 1, 100, level, 12000)
    bat = device(b"BAT0", b"\x0c\x41\xd0\x0c\x0a",
                 b"\x08_STA\x0a\x1f\x08_BIF" + package(0, 1200, 1000) +
                 block(b"\x14", b"_BST\x00\xa4" + bst))
    psr = b"\x08_PSR" + bytes([online])
    if recover:
        # Name (LINE, Zero), Method (_PSR) { Store (LINE, Local0)
        #                                  Store (One, LINE) Return (Local0) }
        psr = b"\x08LINE\x00" + block(b"\x14", b"_PSR\x00\x70LINE\x60\x70\x01LINE\xa4\x60")
    ac = device(b"AC00", b"\x0dACPI0003\x00", psr)
    return block(b"\x10", b"\\_SB_" + bat + ac)


def run(iso, aml, expected, shutdown=False):
    vm = Ciel(iso, mem=8)
    try:
        path = Path(vm.tmp) / "battery.aml"
        path.write_bytes(aml)
        vm.start(extra=["-acpitable", f"sig=SSDT,rev=2,data={path}"])
        vm.select_boot_mode("vbe")
        assert vm.wait_for_serial(expected, 30), vm.serial()
        assert "[mod ] loaded power/battery.ko" in vm.serial(), vm.serial()
        if shutdown:
            assert vm.proc.wait(timeout=5) == 0
        elif "cancelled" not in expected:
            assert "critical battery" not in vm.serial()
    finally:
        vm.stop()
        vm.cleanup()


def removable_bay(iso):
    # Return absent once, then present. Combine 50/100 and 250/900 by
    # capacity, not by averaging percentages.
    def pack(name, sta, remaining, capacity):
        return device(name, b"\x0dPNP0C0A\x00", sta +
                      b"\x08_BIF" + package(0, capacity, capacity) +
                      b"\x08_BST" + package(1, 100, remaining, 12000))

    sta = b"\x08PRES\x00" + block(b"\x14", b"_STA\x00\x70PRES\x60\x70\x0a\x1fPRES\xa4\x60")
    aml = block(b"\x10", b"\\_SB_" + pack(b"BAT0", b"\x08_STA\x0a\x1f", 50, 100) +
                pack(b"BAT1", sta, 250, 900))
    run(iso, aml, "packs=2 flags=9 level=30")


def panel_table(external=False):
    # First _LID is open, second closed, remaining calls open.
    lid = device(b"LID0", b"\x0c\x41\xd0\x0c\x0d", b"\x08POLL\x00" +
                 block(b"\x14", b"_LID\x00\x75POLL\xa4\x92\x93POLL\x0a\x02"))
    zone = block(b"\x5b\x85", b"TZ00\x08_TMP\x0b\x45\x0c")
    bad = block(b"\x5b\x85", b"TZ01\x08_TMP\x0c\xff\xff\xff\xff")
    # Deliberately unordered levels, with zero and a duplicate.
    lcd = block(b"\x5b\x82", b"LCD0\x08_ADR\x0b\x00\x04\x08_BCL" +
                package(80, 40, 80, 0, 20, 40, 40) + b"\x08LEVL\x0a\x50" +
                block(b"\x14", b"_BQC\x00\xa4LEVL") +
                block(b"\x14", b"_BCM\x01\x70\x68LEVL"))
    gpu = block(b"\x5b\x82", b"VGA0\x08_DOD" +
                package(0x80000300 if external else 0x80000400) + lcd)
    return block(b"\x10", b"\\_SB_" + lid + zone + bad + gpu)


def panel(iso, external=False):
    vm = Ciel(iso, mem=8, verbose=False)
    try:
        path = Path(vm.tmp) / "panel.aml"
        path.write_bytes(panel_table(external))
        vm.start(extra=["-acpitable", f"sig=SSDT,rev=2,data={path}"])
        vm.select_boot_mode("vbe")
        assert vm.wait_for_serial("[mem ] desktop:"), vm.serial()
        assert vm.serial().count("loaded power/acpi.ko") == 1
        assert "loaded power/battery.ko" not in vm.serial()
        assert "zones=3141,0,0,0" in vm.serial(), vm.serial()
        if external:
            assert "loaded power/acpi-video.ko" not in vm.serial()
            assert vm.wait_for_serial("lid=2 brightness=0/0", 5)
        else:
            assert vm.wait_for_serial("lid=2 brightness=1/3", 5)
            closed = vm.serial().index("lid=2 brightness=1/3")
            assert vm.wait_for_serial("lid=1 brightness=3/3", 5, closed)
            vm.key("ctrl", "alt", "t")
            assert vm.wait_for_serial("[page] shell.elf")
            vm.line("settings power")
            assert vm.wait_for_serial("'Power'", 8)
            start = len(vm.serial())
            vm.key("minus")
            assert vm.wait_for_serial("lid=1 brightness=2/3", 5, start)
    except Exception:
        print(vm.serial()[-3800:])
        raise
    finally:
        vm.stop()
        vm.cleanup()
    print("8 MiB: shared AML, thermal zones, lid and", "external fallback" if external else
          "panel dim, restore and Settings brightness", "OK")


def tray(iso):
    vm = Ciel(iso, mem=8)
    try:
        path = Path(vm.tmp) / "battery.aml"
        path.write_bytes(table(660, True))
        vm.start(extra=TABLET + ["-acpitable", f"sig=SSDT,rev=2,data={path}"])
        assert vm.wait_for_serial("desktop starting (800x600"), vm.serial()
        click(vm, 718, 585)
        vm.key("down")
        vm.key("ret")
        assert vm.wait_for_serial("[power] plan=0", 5), vm.serial()
        click(vm, 718, 585)
        vm.key("up")
        vm.key("ret")
        assert vm.wait_for_serial("'Power'", 5), vm.serial()
        vm.key("right")
        vm.key("ret")
        assert vm.wait_for_serial("[power] plan=1", 5), vm.serial()
    finally:
        vm.stop()
        vm.cleanup()


if __name__ == "__main__":
    iso = sys.argv[1]
    panel(iso)
    panel(iso, external=True)
    run(iso, table(30, True), "packs=1 flags=3a level=3")
    removable_bay(iso)
    run(iso, table(0xffffffff, False), "packs=1 flags=11 level=0")
    run(iso, table(40, False, True), "[batt] shutdown cancelled")
    run(iso, table(50, False), "[batt] critical shutdown", shutdown=True)
    tray(iso)
