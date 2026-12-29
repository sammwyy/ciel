"""Exercise the active Ethernet backend across ring wrap and link loss."""
import sys
import time

from qemu_test import Ciel


def check(iso, model, driver):
    vm = Ciel(iso, mem=8, verbose=False)
    try:
        vm.start(extra=["-device", "rtl8139", "-netdev", "user,id=lan,restrict=on",
                        "-device", f"{model},netdev=lan,id=nic,mac=52:54:00:12:34:56"])
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("text console ready", 15)
        assert f"{driver} bound" in vm.serial() and "realtek bound" not in vm.serial()
        assert vm.wait_for_serial("(DHCP)", 8)
        vm.cmd("set_link", name="nic", up=False)
        time.sleep(1)
        vm.cmd("set_link", name="nic", up=True)
        time.sleep(1)
        for _ in range(9):
            start = len(vm.serial())
            vm.line("ping 10.0.2.2")
            assert vm.wait_for_serial("reply from 10.0.2.2", 5, start)
        print(model, "DHCP, reconnect and gateway replies: OK")
    except Exception:
        print(vm.serial()[-3200:])
        raise
    finally:
        vm.stop()
        vm.cleanup()


if __name__ == "__main__":
    for model in sys.argv[2:] or ["i82557b", "i82558a", "i82559c", "i82559er",
                                 "e1000-82544gc", "e1000e"]:
        check(sys.argv[1], model, model.split("-")[0] if model.startswith("e1000") else "e100")
