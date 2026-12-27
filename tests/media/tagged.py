"""Wrap the existing tiny samples in tagged containers, without external codecs."""
import base64
from pathlib import Path
import struct
import sys


def comments(values):
    fields = [key + b"=" + value for key, value in values.items()]
    return struct.pack("<II", 0, len(fields)) + b"".join(
        struct.pack("<I", len(field)) + field for field in fields)


def page(header, flags, sequence, lace, data):
    out = bytearray(header[:5] + bytes([flags]) + header[6:18] +
                    struct.pack("<IIB", sequence, 0, len(lace)) + bytes(lace) + data)
    crc = 0
    for byte in out:
        crc ^= byte << 24
        for _ in range(8):
            crc = ((crc << 1) ^ (0x04c11db7 if crc >> 31 else 0)) & 0xffffffff
    struct.pack_into("<I", out, 22, crc)
    return out


def synchsafe(n):
    return bytes((n >> shift) & 127 for shift in (21, 14, 7, 0))


def frame(name, value):
    return name + synchsafe(len(value)) + b"\0\0" + value


def chunk(name, data):
    return name + struct.pack("<I", len(data)) + data + b"\0" * (len(data) % 2)


def tagged(ext, data, image):
    apic = frame(b"APIC", b"\x03image/jpeg\0\x03\0" + image)
    gain = "replaygain_track_gain\0-6.25 dB"
    levels = {b"ReplayGain_Album_Gain": b"+8.50 dB", b"REPLAYGAIN_ALBUM_PEAK": b"0.800000",
              b"replaygain_track_peak": b"0.651234", b"ReplayGain_Track_Peak": b"-5"}
    for key, value in levels.items():
        apic += frame(b"TXXX", b"\x03" + key + b"\0" + value)
    if ext == "wav":
        apic += frame(b"TXXX", b"\x01" + gain.encode("utf-16"))
        info = (b"INFO" + chunk(b"INAM", b"M\xfasica\0") + chunk(b"IART", b"Artist\0") +
                chunk(b"IPRD", b"Album\0"))
        art = b"ID3\x04\0\0" + synchsafe(len(apic)) + apic
        assert data[36:40] == b"data"
        # Retain the PCM chunk, not the demo track's trailing INFO list.
        end = 44 + struct.unpack_from("<I", data, 40)[0]
        return chunk(b"RIFF", data[8:36] + chunk(b"LIST", info) + chunk(b"id3 ", art) + data[36:end])
    if ext == "mp3":
        assert data[:3] == b"ID3" and not any(data[6:9])
        body = (frame(b"TIT2", b"\x02" + "M\u00fasica".encode("utf-16-be")) +
                frame(b"TPE1", b"\x01" + "Artist".encode("utf-16")) +
                apic + frame(b"TALB", b"\x03Album") + frame(b"TXXX", b"\x03" + gain.encode()))
        return b"ID3\x04\0\0" + synchsafe(len(body)) + body + data[10+data[9]:]
    description = b"X" * (50000 if ext == "ogg" else 0)
    picture = (struct.pack(">II", 3, 10) + b"image/jpeg" + struct.pack(">I", len(description)) +
               description + struct.pack(">IIIII", 0, 0, 0, 0, len(image)) + image)
    fields = {b"title": b"M\xc3\xbasica", b"ARTIST": b"Artist", b"AlBuM": b"Album"}
    fields[b"replaygain_track_gain"] = b"-6.25 dB"
    fields.update(levels)
    if ext == "flac":
        assert data[:8] == b"fLaC\0\0\0\x22"
        end = 42
        while True:
            kind = data[end]
            end += 4 + int.from_bytes(data[end+1:end+4], "big")
            if kind & 128:
                break
        tags = comments(fields)
        return (data[:42] + b"\x06" + len(picture).to_bytes(3, "big") + picture +
                b"\x84" + len(tags).to_bytes(3, "big") + tags + data[end:])
    # Split the picture comment across pages; keep the setup and audio packets.
    fields[b"METADATA_BLOCK_PICTURE"] = base64.b64encode(picture)
    tags = b"\x03vorbis" + comments(fields) + b"\x01"
    second = data[58:]
    lace = second[27:27+second[26]]
    setup = second[27+len(lace)+lace[0]:27+len(lace)+sum(lace)]
    audio = second[27+len(lace)+sum(lace):]
    split = 255 * 255
    rest = len(tags) - split
    assert 0 < rest < split and audio[:4] == b"OggS"
    return (data[:58] + page(second, 0, 1, [255]*255, tags[:split]) +
            page(second, 1, 2, [255]*(rest//255) + [rest % 255] + list(lace[1:]), tags[split:] + setup) +
            page(audio, 4, 3, audio[27:27+audio[26]], audio[27+audio[26]:]))


sample, cover, dest = map(Path, sys.argv[1:])
dest.write_bytes(tagged(sample.suffix[1:], sample.read_bytes(), cover.read_bytes()))
