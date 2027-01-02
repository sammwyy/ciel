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
    # Korobeiniki, traditional Russian folk tune.
    "floe": ("Night train - Korobeiniki", 144, 81, [
        ([76, -1, 71, 72, 74, -1, 72, 71], (40, 47, 56, 62)),
        ([69, -1, 69, 72, 76, -1, 74, 72], (45, 52, 57, 60)),
        ([71, -1, -1, 72, 74, -1, 76, -1], (40, 47, 56, 62)),
        ([72, -1, 69, -1, 69, -1, -1, 0], (45, 52, 57, 60)),
        ([74, -1, -1, 77, 81, -1, 79, 77], (38, 45, 53, 57)),
        ([76, -1, -1, 72, 76, -1, 74, 72], (36, 43, 52, 55)),
        ([71, -1, 71, 72, 74, -1, 76, -1], (40, 47, 56, 62)),
        ([72, -1, 69, -1, 69, -1, -1, 0], (45, 52, 57, 60)),
        ([76, -1, -1, -1, 72, -1, -1, -1], (45, 52, 57, 60)),
        ([74, -1, -1, -1, 71, -1, -1, -1], (40, 47, 56, 62)),
        ([72, -1, -1, -1, 69, -1, -1, -1], (45, 52, 57, 60)),
        ([68, -1, -1, -1, 71, -1, -1, -1], (40, 47, 56, 62)),
        ([76, -1, -1, -1, 72, -1, -1, -1], (45, 52, 57, 60)),
        ([74, -1, -1, -1, 71, -1, -1, -1], (40, 47, 56, 62)),
        ([72, -1, 76, -1, 81, -1, -1, -1], (45, 52, 57, 60)),
        ([80, -1, -1, -1, -1, -1, 0, 0], (40, 47, 56, 62)),
    ]),
    # Authentic 16-bar F#-major 142 BPM Nyan Cat chiptune loop (Section A + Section B).
    "nyancat": ("Nyan Cat", 142, 80, [
        # Section A (iconic chorus)
        ([78, -1, 80, -1, 75, 75, -1, 71, 74, 73, 71, -1, 71, -1, 73, -1], (47, 54, 59, 63)),
        ([74, -1, 74, 73, 71, 73, 75, 78, 80, 75, 78, 73, 75, 71, 73, 71], (49, 56, 61, 65)),
        ([75, -1, 78, -1, 80, 75, 78, 73, 75, 71, 74, 75, 74, 73, 71, 73], (51, 58, 63, 66)),
        ([74, -1, 71, 73, 75, 78, 73, 75, 73, 71, 73, -1, 71, -1, 73, -1], (42, 49, 54, 58)),
        ([78, -1, 80, -1, 75, 75, -1, 71, 74, 73, 71, -1, 71, -1, 73, -1], (47, 54, 59, 63)),
        ([74, -1, 74, 73, 71, 73, 75, 78, 80, 75, 78, 73, 75, 71, 73, 71], (49, 56, 61, 65)),
        ([75, -1, 78, -1, 80, 75, 78, 73, 75, 71, 74, 75, 74, 73, 71, 73], (51, 58, 63, 66)),
        ([74, -1, 71, 73, 75, 78, 73, 75, 73, 71, 73, -1, 71, -1, -1,  0], (42, 49, 54, 58)),
        # Section B (bouncy lower verse)
        ([71, -1, 66, 68, 71, -1, 66, 68, 71, 73, 75, 71, 76, 75, 76, 78], (47, 54, 59, 63)),
        ([71, -1, 71, -1, 66, 68, 71, 66, 76, 75, 73, 71, 66, 63, 64, 66], (49, 56, 61, 65)),
        ([71, -1, 66, 68, 71, -1, 66, 68, 71, 71, 73, 75, 71, 66, 68, 66], (51, 58, 63, 66)),
        ([71, -1, 71, 70, 71, 66, 68, 71, 76, 75, 76, 78, 71, -1, 70, -1], (42, 49, 54, 58)),
        ([71, -1, 66, 68, 71, -1, 66, 68, 71, 73, 75, 71, 76, 75, 76, 78], (47, 54, 59, 63)),
        ([71, -1, 71, -1, 66, 68, 71, 66, 76, 75, 73, 71, 66, 63, 64, 66], (49, 56, 61, 65)),
        ([71, -1, 66, 68, 71, -1, 66, 68, 71, 71, 73, 75, 71, 66, 68, 66], (51, 58, 63, 66)),
        ([71, -1, 71, 70, 71, 66, 68, 71, 76, 75, 76, 78, 71, -1, 73, -1], (42, 49, 54, 58)),
    ]),
}

# Tchaikovsky, Op. 71a, Sugar Plum Fairy. Checked against the CC0 Esipoff
# transcription https://noctavepiano.com/en/sheet-music/tchaikovsky-fee-dragee/
# Two-beat bars; melody in sixteenths, plucked bass and answers in eighths.
THEME = [
    ([0,0,91,88,91,0,90,0], [40, (55,59), 52, (57,60)]),
    ([87,0,88,0,86,86,86,0], [52, (58,61), 52, (59,62)]),
    ([85,85,85,0,84,84,84,0], [52, (61,64), 52, (63,66)]),
    ([83,88,84,88,83,0,0,0], [52, (60,66), 52, 0]),
]
SUGAR = [
    ([], [40, (55,59,64), 40, (57,60,66)]),
    ([], [40, (58,61,67), 40, (57,60,63)]),
]*2 + THEME + [
    ([0,0,79,76,79,0,78,0], [46, (55,60), 45, (54,60)]),
    ([84,0,83,0,91,91,91,0], [43, (55,59), 42, (54,58)]),
    ([90,90,90,0,88,88,88,0], [54, (56,59), 54, (58,61)]),
    ([87,90,88,90,87,0,0,0], [47, (54,58), 47, 0]),
] + THEME + [
    ([0,0,76,73,76,0,75,0], [49, (54,61), 54, 0]),
    ([0,0,74,71,74,0,73,0], [47, (52,59), 52, 0]),
    ([0,0,72,69,72,0,71,0], [45, (50,57), 50, 0]),
    ([], [43, (54,57), (52,55), 35]),
]


def vlq(n):
    result = bytes([n & 127])
    while n > 127:
        n >>= 7
        result = bytes([128 | (n & 127)]) + result
    return result


def score(game):
    if game == "prism":
        title, bpm, lead, bars = "Sugar Plum", 72, 8, SUGAR
    else:
        title, bpm, lead, bars = SCORES[game]
    programs = {"snake": (lead, 32, 4, 48), "floe": (lead, 32, 4, 8, 116, 118),
                "prism": (lead, 32, 45, 8), "nyancat": (lead, 38, 81, 0)}
    tracks = [[] for _ in programs[game]]
    tracks[0].append((0, b"\xff\x03" + bytes([len(title)]) + title.encode()))
    tracks[0].append((0, b"\xff\x51\x03" + (60000000//bpm).to_bytes(3, "big")))
    if game == "prism":
        tracks[0].append((0, b"\xff\x58\x04\x02\x02\x18\x08"))
    for ch, program in enumerate(programs[game]):
        midi_ch = 9 if (game == "nyancat" and ch == 3) else ch
        if midi_ch != 9:
            tracks[ch].append((0, bytes([0xc0+midi_ch, program])))
        tracks[ch].append((0, bytes([0xb0+midi_ch, 10, (69, 61, 40, 64, 64, 59)[ch]])))

    unit = 24 if game in ("prism", "nyancat") else 48
    bar_steps = 16 if game == "nyancat" else 8

    def note(channel, offset, pitch, duration, velocity):
        midi_ch = 9 if (game == "nyancat" and channel == 3) else channel
        start = int((bar*bar_steps + offset)*unit)
        tracks[channel].append((start, bytes([0x90+midi_ch, pitch, velocity])))
        tracks[channel].append((start+duration, bytes([0x80+midi_ch, pitch, 0])))

    runs = {7: (52,50,48,47), 11: (47,45,43,42), 15: (67,66,64,62),
            16: (66,64,63,61), 17: (64,62,61,59), 18: (62,60,59,57)}
    for bar, (melody, harmony) in enumerate(bars):
        if game == "prism":
            for i, key in enumerate(melody):
                if key:
                    note(0, i, key, 13 if i%2 else 19, 90 if i%2 else 110)
                    if not i%2:
                        note(3, i, key-12, 14, 48)
            for i, chord in enumerate(harmony):
                if isinstance(chord, tuple):
                    for key in chord:
                        note(2, i*2, key, 26, 61 if bar < 4 else 46)
                elif chord:
                    note(1, i*2, chord, 35, 72)
                    if bar < 4:
                        note(2, i*2, chord+12, 32, 66)
            if bar in runs:
                for i, key in enumerate(runs[bar]):
                    note(2, 6+i/2, key, 11, 83-i*4)
            if bar == 19:
                for i, key in enumerate((71,75,78,83)):
                    note(0, 2+i/2, key, 10, 91)
                note(0, 4, 76, 36, 109)
                note(3, 6, 59, 22, 79)
            continue
        if game == "nyancat":
            root, fifth, third, top = harmony
            for i, key in enumerate(melody):
                if key <= 0:
                    continue
                length = 1
                while i + length < 16 and melody[i + length] == -1:
                    length += 1
                note(0, i, key, 24 * length - 4, 112 if i % 2 == 0 else 98)
            for i in range(8):
                bnote = root if i % 2 == 0 else root + 12
                note(1, i * 2, bnote, 38, 92 if i % 2 == 0 else 74)
                arp = (third + 12, fifth + 12, top + 12, fifth + 12)[i % 4]
                note(2, i * 2 + 1, arp, 20, 48)
            for i in (0, 4, 8, 12):
                note(3, i, 36, 18, 104)
            for i in (4, 12):
                note(3, i, 38, 16, 92)
            for i in (2, 6, 10, 14):
                note(3, i, 42, 10, 62)
            continue
        root, fifth, third, top = harmony
        for i, key in enumerate(melody):
            if key <= 0:
                continue
            length = 1
            while i+length < 8 and melody[i+length] == -1:
                length += 1
            if game == "floe":
                note(0, i, key, 48*length-5, 105 if not i%2 else 93)
                if length > 1:
                    note(3, i+.5, key+12, 28, 42)
            else:
                note(0, i, key, 48*length-6, 109 if not i%2 else 99)
        if game == "floe":
            # Syncopated bass and a half-time bridge under the long notes.
            for i, key in zip((0, 1.5, 3, 4, 6.5), (root, root+12, fifth, root, fifth)):
                note(1, i, key, 43, 91 if i in (0, 4) else 69)
            if bar < 8:
                for i in (1, 3.5, 5, 7):
                    note(2, i, third, 30, 64)
                    note(2, i, top, 30, 55)
            else:
                for i, key in enumerate((root+12, third, top, fifth+12, top, third, root+12, fifth)):
                    note(2, i, key, 59, 72 if i%2 == 0 else 57)
            for i in ((0, 3.5, 5) if bar < 8 or bar >= 12 else (0, 3)):
                note(4, i, 36, 33, 106)
            for i in ((2, 6) if bar < 8 or bar >= 12 else (4,)):
                note(5, i, 38, 34, 92)
            if bar%4 == 3:
                note(5, 7, 42, 16, 64)
                note(5, 7.5, 46, 16, 78)
            continue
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
        events.append((len(bars)*bar_steps*unit, b"\xff\x2f\0"))
        for tick, event in sorted(events, key=lambda e: e[0]):
            track += vlq(tick-previous) + event
            previous = tick
        data += pack(">4sI", b"MTrk", len(track)) + track
    return data


if __name__ == "__main__":
    Path(sys.argv[2]).write_bytes(score(sys.argv[1]))
