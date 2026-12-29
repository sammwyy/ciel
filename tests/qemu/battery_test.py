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
    run(iso, table(30, True), "packs=1 flags=3a level=3")
    removable_bay(iso)
    run(iso, table(0xffffffff, False), "packs=1 flags=11 level=0")
    run(iso, table(40, False, True), "[batt] shutdown cancelled")
    run(iso, table(50, False), "[batt] critical shutdown", shutdown=True)
    tray(iso)
