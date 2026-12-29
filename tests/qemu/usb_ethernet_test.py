"""CDC ECM with RNDIS first, asynchronous input and a pending network job."""
import sys

from qemu_test import Ciel


def check(iso):
    vm = Ciel(iso, mem=8, verbose=False)
    try:
        # QEMU 9.2 always exports 40 as the first byte of iMACAddress.
        vm.start(extra=["-device", "qemu-xhci,id=host", "-device", "usb-kbd,bus=host.0,port=2",
                        "-netdev", "user,id=lan,restrict=on",
                        "-device", "usb-net,bus=host.0,port=1,netdev=lan,id=nic,mac=40:54:00:11:22:33"])
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("text console ready", 15)
        for driver in ("asix", "cdc-ether", "rtl8152"):
            assert vm.serial().count(f"loaded network/{driver}.ko") == 1
        assert vm.wait_for_serial("10.0.2.15 (DHCP)", 8)
        assert "[ecm ] configuration 1, data 1 alt 1, MAC 40:54:00:11:22:33" in vm.serial()
        vm.start_jobs("ping 10.0.2.2", "reply from 10.0.2.2")
        # Remove while waiting for an unanswered local ARP, with bulk IN posted.
        start = len(vm.serial())
        vm.line("ping 10.0.2.199")
        vm.cmd("device_del", id="nic")
        assert vm.wait_for_serial("network device removed", 5, start)
        vm.cmd("netdev_add", type="user", id="next", restrict=True)
        vm.cmd("device_add", driver="usb-net", bus="host.0", port="1", netdev="next",
               id="replacement", mac="40:54:00:aa:bb:cc")
        assert vm.wait_for_serial("MAC 40:54:00:aa:bb:cc", 6, start)
        assert vm.wait_for_serial("10.0.2.15 (DHCP)", 8, start)
        vm.start_jobs("ping 10.0.2.2", "reply from 10.0.2.2")
        vm.run_program("hello", status=17)
        print("xHCI CDC ECM: alternate interface, DHCP, hot removal and new MAC: OK")
    except Exception:
        print(vm.serial()[-3600:])
        raise
    finally:
        vm.stop()
        vm.cleanup()


if __name__ == "__main__":
    check(sys.argv[1])
