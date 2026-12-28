"""Rebuild Sky from FluidR3 GM (MIT, Frank Wen). Requires NumPy and SciPy.

python3 tools/sky_bank.py /usr/share/soundfonts/FluidR3_GM.sf2 third_party/fluidr3/sky.sf2
"""
import hashlib
from pathlib import Path
from struct import pack, unpack_from
import sys
import numpy as np
from scipy.signal import resample_poly


# GM program, name, sample, root key, cycles, attack/decay/release (octaves
# relative to one second), sustain attenuation in centibels.
PATCHES = [
    (0, "Piano", 1147, 54, 19, -10, 0, -2, 180),
    (4, "Rhodes", 802, 60, 27, -10, 0, -2, 240),
    (8, "Celesta", 707, 78, 77, -10, 0, -1, 360),
    (12, "Marimba", 671, 60, 25, -10, -1, -3, 420),
    (21, "Accordion", 279, 72, 63, -9, -1, -4, 60),
    (32, "Acoustic bass", 1285, 36, 6, -10, -1, -3, 180),
    (45, "Pizzicato", 301, 56, 20, -10, -1, -3, 420),
    (48, "Strings", 533, 61, 36, -5, 0, -2, 60),
    (73, "Flute", 224, 67, 38, -9, 0, -3, 60),
    (80, "Pocket lead", None, 69, 20, -8, -2, -5, 60),
    (81, "Glass lead", "glass", 69, 20, -9, -2, -4, 60),
    (116, "Low drum", "kick", 36, 0, -10, -1, -4, 240),
    (118, "Wire drum", "snare", 38, 0, -10, -1, -4, 240),
]


def chunk(tag, data):
    return tag + pack("<I", len(data)) + data + bytes(len(data) % 2)


def extract(source, i, key, cycles):
    if i in ("kick", "snare"):
        t = np.arange(1450)/11025
        if i == "kick":
            wave = np.sin(2*np.pi*(54*t+2.1*(1-np.exp(-85*t))))*np.exp(-29*t)
        else:
            noise = np.random.default_rng(19).uniform(-1, 1, len(t))
            wave = (.68*noise+.32*np.sin(2*np.pi*185*t))*np.exp(-33*t)
        wave[-100:] *= np.linspace(1, 0, 100)
        # The continuous-loop player sustains silence after a one-shot.
        return np.rint(wave*29000).astype("<i2").tobytes()+bytes(96), len(t), len(t)+40
    if i == "glass":
        length = round(11025*cycles/440)
        phase = np.arange(3*length+8)*(2*np.pi*cycles/length)
        depth = .34+1.4*np.maximum(0, 1-np.arange(len(phase))/(length*2))**3
        wave = np.sin(phase+depth*np.sin(phase*2))+.16*np.sin(phase*2)
        return np.rint(wave*21000).astype("<i2").tobytes(), length*2, length*3
    if i is None:
        # Mellow square lead. Keep the upper harmonics below Nyquist even
        # at the top of the melody, and loop only after the initial accent.
        length = round(11025*cycles/440)
        phase = np.arange(2*length+8)*(2*np.pi*cycles/length)
        pulse = np.sin(phase)+.27*np.sin(3*phase)+.12*np.sin(5*phase)
        pulse[:length] += np.linspace(.19, 0, length)*np.sin(phase[:length]*2)
        return np.rint(pulse*20300).astype("<i2").tobytes(), length, 2*length
    header = source.rindex(b"shdr")+8+46*i
    start, end, _, _, rate = unpack_from("<5I", source, header+20)
    pcm = np.frombuffer(source, "<i2", end-start, source.index(b"smpl")+8+2*start)
    signal = resample_poly(pcm[:rate//2].astype(float), 11025, rate)
    attack = np.flatnonzero(abs(signal) > abs(signal).max()*.008)[0]
    signal = signal[max(0, attack-12):]
    # Match phases near the requested loop length, then crossfade the
    # tail into the loop. Keep the instrument's original attack intact.
    period = round(11025*cycles/(440*2**((key-69)/12)))
    stop, blend = 3550, 410

    def cost(length):
        a = signal[stop-blend:stop]
        b = signal[stop-blend-length:stop-length]
        return np.mean((a-b)**2)

    length = min(range(period-10, period+11), key=cost)
    mix = np.linspace(0, 1, blend)
    signal[stop-blend:stop] *= 1-mix
    signal[stop-blend:stop] += mix*signal[stop-blend-length:stop-length]
    signal[stop:stop+8] = signal[stop-length:stop-length+8]
    signal = signal[:stop+8]
    gain = min(30000/abs(signal).max(), 10300/np.sqrt(np.mean(signal**2)))
    return np.rint(signal*gain).astype("<i2").tobytes(), stop-length, stop


def bank(source):
    assert hashlib.sha256(source).hexdigest() == "74594e8f4250680adf590507a306655a299935343583256f3b722c48a1bc1cb0"
    info = (b"INFO" + chunk(b"ifil", pack("<HH", 2, 1)) + chunk(b"isng", b"EMU8000\0") +
            chunk(b"INAM", b"Sky - Ciel\0\0") + chunk(b"IENG", b"Ciel\0\0") +
            chunk(b"ICOP", b"FluidR3 samples: Frank Wen (MIT)\0\0"))
    samples = bytearray()
    tables = {tag: bytearray() for tag in
              (b"phdr", b"pbag", b"pmod", b"pgen", b"inst", b"ibag", b"imod", b"igen", b"shdr")}
    for i, (program, name, index, key, cycles, attack, decay, release, sustain) in enumerate(PATCHES):
        name = name.encode()
        start = len(samples) // 2
        wave, loop, stop = extract(source, index, key, cycles)
        samples += wave + bytes(92)
        tables[b"phdr"] += pack("<20sHHHIII", name, program, 0, i, 0, 0, 0)
        tables[b"pbag"] += pack("<HH", i, 0)
        tables[b"pgen"] += pack("<HH", 41, i)
        tables[b"inst"] += pack("<20sH", name, i)
        tables[b"ibag"] += pack("<HH", len(tables[b"igen"]) // 4, 0)
        for op, value in ((34, attack*1200), (36, decay*1200), (37, sustain),
                          (38, release*1200), (54, 1), (53, i)):
            tables[b"igen"] += pack("<Hh", op, value)
        tables[b"shdr"] += pack("<20sIIIIIBbHH", name, start, start+len(wave)//2,
                                start+loop, start+stop, 11025, key, 0, 0, 1)
    n = len(PATCHES)
    tables[b"phdr"] += pack("<20sHHHIII", b"EOP", 0, 0, n, 0, 0, 0)
    tables[b"inst"] += pack("<20sH", b"EOI", n)
    tables[b"shdr"] += pack("<20s26x", b"EOS")
    for prefix in (b"i", b"p"):
        gen = tables[prefix+b"gen"]
        tables[prefix+b"bag"] += pack("<HH", len(gen)//4, 0)
        gen += bytes(4)
        tables[prefix+b"mod"] += bytes(10)
    pdta = b"pdta" + b"".join(chunk(tag, data) for tag, data in tables.items())
    return chunk(b"RIFF", b"sfbk" + chunk(b"LIST", info) +
                 chunk(b"LIST", b"sdta" + chunk(b"smpl", samples)) + chunk(b"LIST", pdta))


if __name__ == "__main__":
    Path(sys.argv[2]).write_bytes(bank(Path(sys.argv[1]).read_bytes()))
