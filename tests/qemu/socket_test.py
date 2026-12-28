"""Exercise descriptor sockets without a NIC, then from the host over Ethernet."""
import socket
import sys

from qemu_test import Ciel


def run(iso, external):
    vm = Ciel(iso, mem=8 if external else 4, verbose=False)
    devices = ["-cpu", "pentium,-apic"]
    ports = {}
    if external:
        net = "user,id=lan"
        for name, kind in (("tcp", socket.SOCK_STREAM), ("udp", socket.SOCK_DGRAM)):
            with socket.socket(type=kind) as sock:
                sock.bind(("127.0.0.1", 0))
                ports[name] = sock.getsockname()
            net += f",hostfwd={name}:127.0.0.1:{ports[name][1]}-:4268"
        devices.extend(["-netdev", net, "-device", "e1000,netdev=lan"])
    else:
        devices.extend(["-nic", "none"])
    try:
        vm.start(extra=devices)
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("text console ready", 20), vm.serial()
        if not external:
            vm.run_program("sockets", args="pressure")
        for name in ("udp", "tcp"):
            if not external:
                vm.run_program("sockets", args=name)
                continue
            start = len(vm.serial())
            vm.line(f"run /tests/sockets.elf {name} lan")
            assert vm.wait_for_serial("socket ready", start=start), vm.serial()[start:]
            payload = b"one\0two\0"
            kind = socket.SOCK_STREAM if name == "tcp" else socket.SOCK_DGRAM
            with socket.socket(type=kind) as sock:
                sock.settimeout(6)
                sock.connect(ports[name])
                sock.sendall(payload)
                assert sock.recv(32) == payload, vm.serial()[start:]
                if name == "tcp":
                    assert sock.recv(1) == b""
            assert vm.wait_for_serial("ring 3 exit status 0\n", start=start), vm.serial()[start:]
            with socket.socket(type=kind) as server:
                server.bind(("127.0.0.1", 0))
                server.settimeout(8)
                if name == "tcp":
                    server.listen()
                start = len(vm.serial())
                vm.line(f"run /tests/sockets.elf {name} {server.getsockname()[1]}")
                if name == "tcp":
                    conn, _ = server.accept()
                    with conn:
                        conn.settimeout(6)
                        assert conn.recv(len(payload), socket.MSG_WAITALL) == payload
                        assert conn.recv(1) == b""
                        conn.sendall(payload)
                else:
                    data, peer = server.recvfrom(32)
                    assert data == payload
                    server.sendto(data, peer)
                assert vm.wait_for_serial("ring 3 exit status 0\n", start=start), vm.serial()[start:]
    finally:
        vm.stop()
        vm.cleanup()


if __name__ == "__main__":
    run(sys.argv[1], False)
    print("4 MiB Pentium: UDP and threaded TCP loopback without Ethernet: OK")
    run(sys.argv[1], True)
    print("8 MiB Pentium: Ethernet UDP and TCP clients and servers: OK")
