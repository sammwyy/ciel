"""Exercise descriptor sockets without a NIC, then from the host over Ethernet."""
import socket
import struct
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
            vm.run_program("sockets", args="udp6")
            vm.run_program("sockets", args="tcp6")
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


def checksum(src, dst, proto, data):
    pseudo = src + dst + struct.pack("!II", len(data), proto)
    packet = pseudo + data + bytes(len(data) % 2)
    total = sum(x[0] for x in struct.iter_unpack("!H", packet))
    while total >> 16:
        total = (total & 65535) + (total >> 16)
    return total ^ 65535


def link_local(iso, wire):
    """One private virtual Ethernet link; no host interface or DHCP required."""
    vm = Ciel(iso, mem=8, verbose=False)
    wire.bind(("127.0.0.1", 0))
    wire.settimeout(8)
    host = socket.inet_pton(socket.AF_INET6, "fe80::1")
    guest = socket.inet_pton(socket.AF_INET6, "fe80::5054:ff:fe12:3456")
    mac = bytes.fromhex("020000000001")
    try:
        vm.start(extra=("-cpu", "pentium,-apic", "-netdev",
                        f"socket,id=lan,udp=127.0.0.1:{wire.getsockname()[1]},localaddr=127.0.0.1:0",
                        "-device", "e1000,netdev=lan,mac=52:54:00:12:34:56"))
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("text console ready", 20), vm.serial()
        start = len(vm.serial())
        vm.line("run /tests/sockets.elf udp6 4268")
        for _ in range(16):
            frame, peer = wire.recvfrom(2048)
            if frame[12:14] != b"\x86\xdd":
                continue
            proto, src, dst, data = frame[20], frame[22:38], frame[38:54], frame[54:]
            assert src == guest and not checksum(src, dst, proto, data)
            if proto == 58:
                assert data[0] == 135 and data[8:24] == host and frame[21] == 255
                reply = b"\x88\0\0\0\x60\0\0\0" + host + b"\x02\x01" + mac
                offset = 2
            else:
                assert proto == 17 and dst == host and frame[:6] == mac
                port, service, length, check = struct.unpack("!HHHH", data[:8])
                assert service == 4268 and length == len(data) and check and data[8:] == b"one\0two\0"
                reply = struct.pack("!HHHH", service, port, length, 0) + data[8:]
                offset = 6
            check = struct.pack("!H", checksum(host, guest, proto, reply))
            header = struct.pack("!IHBB", 6 << 28, len(reply), proto, 255) + host + guest
            wire.sendto(frame[6:12] + mac + b"\x86\xdd" + header +
                        reply[:offset] + check + reply[offset+2:], peer)
            if proto == 17:
                break
        assert vm.wait_for_serial("ring 3 exit status 0\n", start=start), vm.serial()[start:]
    finally:
        vm.stop()
        vm.cleanup()


if __name__ == "__main__":
    run(sys.argv[1], False)
    print("4 MiB Pentium: IPv4/IPv6 UDP and threaded TCP loopback without Ethernet: OK")
    run(sys.argv[1], True)
    print("8 MiB Pentium: Ethernet UDP and TCP clients and servers: OK")
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as wire:
        link_local(sys.argv[1], wire)
    print("8 MiB Pentium: IPv6 link-local neighbor resolution and Ethernet UDP: OK")
