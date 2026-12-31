#!/usr/bin/env python3
"""Packs the loading screen's sound for the kernel.

    python3 make_bootsound.py

Turns bootsound.wav (44.1 kHz stereo) into ntoskrnl/inbv/resources/bootsnd.bin: 48 kHz stereo in 4 bits per sample
(IMA ADPCM, left in the low half of each byte), after 4 bytes that count the samples. ntoskrnl/inbv/bootsnd.c plays it.
Needs Python 3 with numpy and scipy.
"""
import struct
from pathlib import Path
import numpy as np
from scipy.io import wavfile
from scipy.signal import resample_poly

HERE = Path(__file__).resolve().parent
OUT = HERE.parents[2] / 'ntoskrnl/inbv/resources/bootsnd.bin'
SECONDS, FADE, VOLUME = 4.4, .8, 10 ** (-3 / 20)

STEP = [7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130,
        143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282,
        1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630,
        9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767]
MOVE = [-1, -1, -1, -1, 2, 4, 6, 8]


def pack(samples):
    """One channel: the codes, and what the player will make of them"""
    value = index = 0
    codes, heard = [], []
    for s in samples:
        step, d = STEP[index], int(s) - value
        code = min(7, (abs(d) << 2) // step)
        change = (step >> 3) + (step >> 2) * (code & 1) + (step >> 1) * (code >> 1 & 1) + step * (code >> 2)
        value = max(-32768, min(32767, value - change if d < 0 else value + change))
        index = max(0, min(88, index + MOVE[code]))
        codes.append(code | (8 if d < 0 else 0))
        heard.append(value)
    return codes, heard


def main():
    rate, x = wavfile.read(HERE / 'bootsound.wav')
    x = resample_poly(x.astype(float), 160, 147, axis=0)[:int(SECONDS * 48000)] * VOLUME
    x *= np.clip((len(x) - np.arange(len(x))) / (FADE * 48000), 0, 1)[:, None] ** 2
    x = x.round().astype(int)
    (l, a), (r, b) = pack(x[:, 0]), pack(x[:, 1])
    OUT.write_bytes(struct.pack('<I', len(x)) + bytes(p | q << 4 for p, q in zip(l, r)))
    noise = np.stack([a, b], 1) - x
    print(f'{OUT.name}: {OUT.stat().st_size} bytes, noise {10 * np.log10((noise ** 2).mean() / (x ** 2).mean()):.0f} dB below the sound')


main()
