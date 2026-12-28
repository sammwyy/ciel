"""Small original MIDI arrangements. 96 ticks per quarter note."""
from pathlib import Path
from struct import pack
import sys


# Each row is a bar: melody (0 = rest, -1 = tie) and its harmonic foundation.
SCORES = {
    # The Orchard, original.
    "snake": ("The Orchard", 110, 73, [
        ([76, -1, 79, 81, 83, -1, 79, 76], (48, 55, 59, 64)),
        ([74, -1, 71, 74, 79, -1, 0, 74], (43, 50, 59, 62)),
        ([72, 76, 79, -1, 81, -1, 84, 83], (45, 52, 60, 64)),
        ([81, -1, 79, 76, 77, -1, 0, 79], (41, 48, 57, 60)),
        ([81, 84, 86, -1, 84, 81, 79, -1], (50, 57, 60, 65)),
        ([83, -1, 79, 76, 74, 76, 79, -1], (47, 55, 59, 64)),
        ([77, 81, 79, 77, 74, -1, 71, 74], (43, 50, 59, 65)),
        ([72, -1, -1, 0, 67, 71, 72, 74], (48, 55, 59, 64)),
    ]),
}

def vlq(n):
    result = bytes([n & 127])
    while n > 127:
        n >>= 7
        result = bytes([128 | (n & 127)]) + result
    return result


def score(game):
    title, bpm, lead, bars = SCORES[game]
    tracks = [[] for _ in range(4)]
    tracks[0].append((0, b"\xff\x03" + bytes([len(title)]) + title.encode()))
    tracks[0].append((0, b"\xff\x51\x03" + (60000000//bpm).to_bytes(3, "big")))
    for ch, program in enumerate((lead, 32, 4, 48)):
        tracks[ch].append((0, bytes([0xc0+ch, program])))
        tracks[ch].append((0, bytes([0xb0+ch, 10, (69, 61, 40, 86, 64, 59)[ch]])))

    unit = 48

    def note(channel, offset, pitch, duration, velocity):
        start = int((bar*8 + offset)*unit)
        tracks[channel].append((start, bytes([0x90+channel, pitch, velocity])))
        tracks[channel].append((start+duration, bytes([0x80+channel, pitch, 0])))

    for bar, (melody, harmony) in enumerate(bars):
        root, fifth, third, top = harmony
        for i, key in enumerate(melody):
            if key <= 0:
                continue
            length = 1
            while i+length < 8 and melody[i+length] == -1:
                length += 1
            note(0, i, key, 48*length-6, 109 if not i%2 else 99)
        for i, key in enumerate((root, fifth, root, fifth)):
            note(1, 2*i, key, 58, 73 if i%2 else 88)
            note(2, 2*i+1, third if i%2 else top, 38, 73)
            note(2, 2*i+1, fifth+12, 33, 50)
        note(3, 0, top, 350, 37)
        note(3, 0, third, 350, 32)
    data = pack(">4sIHHH", b"MThd", 6, 1, len(tracks), 96)
    for events in tracks:
        track = bytearray()
        previous = 0
        events.append((len(bars)*8*unit, b"\xff\x2f\0"))
        for tick, event in sorted(events, key=lambda e: e[0]):
            track += vlq(tick-previous) + event
            previous = tick
        data += pack(">4sI", b"MTrk", len(track)) + track
    return data


if __name__ == "__main__":
    Path(sys.argv[2]).write_bytes(score(sys.argv[1]))
