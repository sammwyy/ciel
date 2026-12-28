"""Exercise descriptor sockets without a NIC, then from the host over Ethernet."""
import socket
import struct
import sys
import time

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
                if data[0] == 133:
                    continue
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


def routed(iso, wire, fast):
    """One router, IPv4 DNS or IPv6-only RDNSS, off-link IPv6 UDP and TCP."""
    vm = Ciel(iso, mem=8, verbose=False)
    wire.bind(("127.0.0.1", 0))
    wire.settimeout(8)
    mac = bytes.fromhex("020000000001")
    guest_mac = bytes.fromhex("525400123456")
    ip = lambda s: socket.inet_pton(socket.AF_INET6, s)
    router, remote = ip("fe80::1"), ip("2001:db8:2::7")
    guest = ip("2001:db8:1:0:5054:ff:fe12:3456")
    dns, client = socket.inet_aton("192.0.2.1"), socket.inet_aton("192.0.2.2")

    def send(proto, payload, dest=guest_mac):
        wire.sendto(dest + mac + struct.pack("!H", proto) + payload, peer)

    def send6(proto, body, src=remote, dst=guest, dest=guest_mac):
        offset = {58: 2, 17: 6, 6: 16}[proto]
        check = struct.pack("!H", checksum(src, dst, proto, body))
        send(0x86dd, struct.pack("!IHBB", 6 << 28, len(body), proto, 255) + src + dst +
             body[:offset] + check + body[offset+2:], dest)

    def tcp(flags, ack, data=b"", offset=0, options=b""):
        if flags & 2:
            options = b"\x02\x04\x02\x00\x04\x02\3\3\3\0\0\0"
        send6(6, struct.pack("!HHIIBBHHH", 4268, port, 700 if flags & 2 else 701 + offset,
                             ack & 0xffffffff, 80 + 4 * len(options), flags,
                             1024 if flags & 2 else 512, 0, 0) + options + data)

    try:
        vm.start(extra=("-cpu", "pentium,-apic", "-netdev",
                        f"socket,id=lan,udp=127.0.0.1:{wire.getsockname()[1]},localaddr=127.0.0.1:0",
                        "-device", "e1000,netdev=lan,mac=52:54:00:12:34:56"))
        vm.select_boot_mode("text")
        assert vm.wait_for_serial("text console ready", 20), vm.serial()[-500:]
        assert vm.wait_for_serial("No DHCP lease", 15), vm.serial()[-500:]
        start = len(vm.serial())
        vm.line("run /tests/sockets.elf " + ("only6" if fast else "routed"))
        dad = answered = echoed = False
        received = 0
        segments = 0
        dropped = repeated = False
        duplicates = 0
        for _ in range(64):
            frame, peer = wire.recvfrom(2048)
            if frame[12:14] == b"\x08\x06":
                assert frame[38:42] == dns
                send(0x806, frame[14:20] + b"\0\2" + mac + dns + guest_mac + client)
                continue
            if frame[12:14] == b"\x08\x00":
                if frame[36:38] != b"\0\x35":
                    continue
                assert not fast
                q = frame[42:14+int.from_bytes(frame[16:18], "big")]
                assert q[12:] == b"\4echo\4test\0\0\x1c\0\1"
                a = q[:2] + b"\x81\x80\0\1\0\1\0\0\0\0" + q[12:]
                a += b"\xc0\x0c" + struct.pack("!HHIH", 28, 1, 60, 16) + remote
                udp = b"\0\x35" + frame[34:36] + struct.pack("!HH", len(a)+8, 0) + a
                h = struct.pack("!BBHHHBBH", 69, 0, 20+len(udp), 1, 0, 64, 17, 0) + dns + client
                total = sum(v[0] for v in struct.iter_unpack("!H", h))
                while total >> 16:
                    total = (total & 65535) + (total >> 16)
                send(0x800, h[:10] + struct.pack("!H", total ^ 65535) + h[12:] + udp)
                answered = True
                continue
            if frame[12:14] != b"\x86\xdd":
                continue
            proto, src, dst = frame[20], frame[22:38], frame[38:54]
            body = frame[54:54+int.from_bytes(frame[18:20], "big")]
            assert not checksum(src, dst, proto, body)
            if proto == 58:
                if body[0] == 133:
                    ra = struct.pack("!BBHBBHII", 134, 0, 0, 64, 0, 600, 0, 0)
                    ra += struct.pack("!BBBBIII", 3, 4, 64, 192, 900, 600, 0) + ip("2001:db8:1::")
                    if fast:
                        ra += struct.pack("!BBHI", 25, 3, 0, 600) + router
                    send6(58, ra, router, ip("ff02::1"), bytes.fromhex("333300000001"))
                elif body[0] == 135 and src == bytes(16):
                    assert body[8:24] == guest
                    dad = True
                else:
                    assert body[0] == 135 and body[8:24] == router
                    send6(58, b"\x88\0\0\0\xe0\0\0\0" + router + b"\2\1" + mac, router, src)
                continue
            if proto == 17 and body[2:4] == b"\0\x35":
                assert fast and dst == router and body[:2] == b"\xc0\0"
                q = body[8:]
                assert q[12:] == b"\4echo\4test\0\0\x1c\0\1"
                a = q[:2] + b"\x81\x80\0\1\0\1\0\0\0\0" + q[12:]
                a += b"\xc0\x0c" + struct.pack("!HHIH", 28, 1, 60, 16) + remote
                send6(17, struct.pack("!HHHH", 53, 49152, len(a)+8, 0) + a, router, src)
                answered = True
                continue
            assert answered and dad and src == guest and dst == remote and frame[:6] == mac
            port = int.from_bytes(body[:2], "big")
            if proto == 17:
                assert body[8:] == b"one\0two\0"
                send6(17, body[2:4] + body[:2] + body[4:6] + b"\0\0" + body[8:])
                echoed = True
                continue
            assert proto == 6 and echoed
            seq = int.from_bytes(body[4:8], "big")
            payload = body[(body[12] >> 4) * 4:]
            if body[13] & 2:
                assert body[20:25] == b"\4\2\3\3\0"
                base = seq + 1
                tcp(18, base)
            elif payload:
                offset = (seq - base) & 0xffffffff
                assert payload == bytes(i % 251 for i in range(offset, offset + len(payload)))
                if not dropped and received == 2048:
                    dropped = True
                    loss = time.monotonic()
                    continue
                if offset != received:
                    if fast and dropped and received == 2048:
                        edges = [2304, 3072] if offset == 2560 else [3328, offset + len(payload)]
                        option = b"\1\1\5\12" + struct.pack("!II", *((base + n) & 0xffffffff for n in edges))
                        tcp(16, base + received, options=option)
                        duplicates += 1
                    continue
                if fast and dropped and received == 2048:
                    assert duplicates == 3
                    assert len(payload) == 256
                    received = 3072
                    continue  # Require the second repair before any partial ACK.
                elif fast and dropped and received == 3072:
                    assert len(payload) == 256
                    received = 4096
                else:
                    if dropped and received == 2048:
                        assert time.monotonic() - loss >= .15
                    received += len(payload)
                segments += 1
                if segments > 1:  # First two segments must arrive without an ACK.
                    tcp(16, base + received)
            elif body[13] & 1:
                assert received == 4096 and dropped
                tcp(17, seq + 1, b"efgh", offset=4)
                final = seq + 1
            elif received == 4096 and int.from_bytes(body[8:12], "big") == 701 and body[12] > 80:
                if body[20:32] == b"\1\1\5\12" + struct.pack("!II", 705, 709):
                    tcp(16, final, b"cdef", offset=2)
                else:
                    assert body[20:32] == b"\1\1\5\12" + struct.pack("!II", 703, 709)
                    tcp(16, final, b"ab")
            elif received == 4096 and int.from_bytes(body[8:12], "big") == 710:
                if not repeated:
                    assert vm.wait_for_serial("ring 3 exit status 0\n", start=start), vm.serial()[start:]
                    time.sleep(.1)
                    tcp(17, final, b"efgh", offset=4)
                    repeated = True
                    continue
                break
        else:
            raise AssertionError("missing TIME_WAIT ACK")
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
    for fast in (False, True):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as wire:
            routed(sys.argv[1], wire, fast)
    print("8 MiB Pentium: SLAAC, AAAA, TCP loss, SACK, reassembly and TIME_WAIT: OK")
