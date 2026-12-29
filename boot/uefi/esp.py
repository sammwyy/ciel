"""Build a deterministic, small FAT12 EFI System Partition for Ciel."""
import struct


def esp_image(loader, kernel, ap, symbols, command, digest):
    # Keep the payload header at sector 16 for Installer's root selector.
    header = struct.pack("<IIII128s32s336x", 0x4349454c, len(kernel), symbols["_start"],
                         symbols["__kernel_end"], command.encode("ascii"), digest)
    payload = header + kernel + ap
    first = 16 + len(payload) // 512
    sectors = ((first + (len(loader) + 511) // 512 + 64 + 2047) // 2048) * 2048 - 64
    if sectors > 4032:
        raise ValueError("boot payload exceeds the FAT12 ESP layout")
    disk = bytearray(sectors * 512)
    # One reserved sector, one 12-sector FAT, one root sector, EFI, BOOT.
    struct.pack_into("<3s8sHBHBHHBHHHII", disk, 0, b"\xeb\x3c\x90", b"CIEL    ",
                     512, 1, 1, 1, 16, sectors, 0xf8, 12, 32, 64, 0, 0)
    struct.pack_into("<BBBI11s8s", disk, 36, 128, 0, 41, int.from_bytes(digest[:4], "little"),
                     b"NO NAME    ", b"FAT12   ")
    disk[62:64] = b"\xeb\xfe"
    disk[510:515] = b"\x55\xaa\xf8\xff\xff"

    def entry(sector, slot, name, cluster, data=None):
        size = len(data) if data else 0
        struct.pack_into("<11sB10xHHHI", disk, sector * 512 + slot * 32, name.ljust(11), 32 if data else 16,
                         0, 0x2821, cluster, size)
        if not data:
            return
        pos = (cluster + 12) * 512
        disk[pos:pos + size] = data
        chain(cluster, (size + 511) // 512)

    def chain(cluster, count):
        for i in range(cluster, cluster + count):
            off, shift = 512 + 3 * i // 2, (i & 1) * 4
            value = i + 1 if i + 1 < cluster + count else 0xfff
            prev, = struct.unpack_from("<H", disk, off)
            struct.pack_into("<H", disk, off, prev | (value << shift))

    chain(2, 1)
    chain(3, 1)
    entry(13, 0, b"EFI", 2)
    entry(13, 1, b"CIEL    BIN", 4, payload)
    for sector in (14, 15):
        entry(sector, 0, b".", sector - 12)
        entry(sector, 1, b"..", 0 if sector == 14 else 2)
    entry(14, 2, b"BOOT", 3)
    entry(15, 2, b"BOOTX64 EFI", first - 12, loader)
    return disk
