#!/usr/bin/env python3
"""Makes PawOS's system sounds from scratch: every one in three flavors, so the best can be picked.

    python3 make_sounds.py            writes the ones named in PICKS to media/sounds
    python3 make_sounds.py FOLDER     writes all of them to FOLDER/<sound>-<flavor>.wav, for listening

glass: little bells. wood: warm wooden bars, like a marimba. moon: soft round tones with a breath of air.
Needs Python 3 with numpy and scipy. No recordings are used.
"""
import sys, zlib
from pathlib import Path
import numpy as np
from scipy.io import wavfile
from scipy.signal import butter, sosfilt, fftconvolve

SR = 44100
hz = lambda m: 440 * 2 ** ((m - 69) / 12)
span = lambda d: np.arange(int(d * SR)) / SR


def noise(n, lo, hi, rng):
    return sosfilt(butter(2, (lo, hi), 'band', fs=SR, output='sos'), rng.normal(0, 1, n))


def tone(flavor, m, d, rng):
    """One note. The flavors share the melody and differ in what plays it."""
    f = hz(m)
    if flavor == 'glass':
        t = span(max(d, 1.5) * 1.1)
        x = sum(a * np.sin(2 * np.pi * f * r * t) * np.exp(-k * t) for r, a, k in ((1, 1, 2.6), (2, .30, 4), (3.01, .15, 6), (5.4, .05, 12)))
        attack = .004
    elif flavor == 'wood':
        f /= 2
        t = span(max(d, .8))
        x = sum(a * np.sin(2 * np.pi * f * r * t) * np.exp(-k * t) for r, a, k in ((1, 1, 5.5), (2, .22, 8), (3.93, .34, 15), (9.6, .06, 40)))
        tap = noise(len(t), 300, 1400, rng) * np.exp(-t * 130)
        x, attack = x + .5 * tap, .003
    else:
        f /= 2
        t = span(max(d, 1.0) * 1.1)
        wob = 1 + .0022 * np.sin(2 * np.pi * 4.6 * t) * np.clip(t / .5, 0, 1)
        ph = 2 * np.pi * np.cumsum(f * wob) / SR
        x = (np.sin(ph) + .34 * np.sin(2 * ph) + .13 * np.sin(3 * ph)) * np.exp(-3.1 * t)
        x += .10 * noise(len(t), 900, 2600, rng) * np.exp(-9 * t)
        attack = .028
    x *= np.minimum(1, t / attack)
    return x * np.clip((t[-1] - t) / .06, 0, 1)


def pad(ms, d, rise=.5):
    t = span(d)
    x = 0
    for m in ms:
        for c, p in ((-.0016, 0), (0, 1.1), (.0018, 2.3)):
            x = x + np.sin(2 * np.pi * hz(m) * (1 + c) * t + p) + .22 * np.sin(4 * np.pi * hz(m) * (1 + c) * t)
    return x / 3 / len(ms) * np.clip(t / rise, 0, 1) ** 1.4 * np.clip((d - t) / (d - rise), 0, 1) ** 1.5


def thump(f=95, d=.22, bend=1.5):
    """A paw on a carpet."""
    t = span(d)
    return np.sin(2 * np.pi * np.cumsum(f * (1 + (bend - 1) * np.exp(-t * 45))) / SR) * np.exp(-t * 20) * np.minimum(1, t / .004)


def paper(d, rng):
    """Crumpling: many tiny crackles."""
    n = int(d * SR)
    x = np.zeros(n)
    for at in np.sort(rng.beta(1.3, 1.8, 90)) * (d - .06):
        w = rng.uniform(.006, .03)
        g = noise(int(.05 * SR), 700, 5200, rng) * np.exp(-span(.05) / w)
        i = int(at * SR)
        x[i:i + len(g)] += g[:n - i] * rng.uniform(.2, 1)
    return x


# notes: (start, note, loudness, side). D major, like the sound of the loading screen.
SOUNDS = {
    'hello': dict(db=-22, len=3.0, notes=[(0, 69, .7, -.4), (.17, 74, .8, .3), (.34, 76, .7, -.2), (.62, 81, 1, .2), (.62, 73, .45, -.5), (.95, 78, .5, .5)],
                  pad=((50, 57, 61, 66), .05, 2.8, .35)),
    'goodbye': dict(db=-23, len=2.9, notes=[(0, 81, .8, .3), (.24, 78, .75, -.3), (.50, 74, .75, .2), (.86, 69, .9, 0), (.86, 62, .5, 0)],
                    pad=((50, 57, 62), .1, 2.7, .6)),
    'log off': dict(db=-25, len=1.7, notes=[(0, 78, .8, .25), (.20, 74, .8, -.25), (.42, 69, .9, 0)]),
    'note': dict(db=-26, len=1.3, notes=[(0, 81, .7, -.15), (.11, 86, .9, .15)]),
    'careful': dict(db=-25, len=1.3, notes=[(0, 78, .9, 0), (.15, 78, .7, 0), (.32, 76, .9, 0)]),
    'oops': dict(db=-25, len=1.3, notes=[(0, 70, .9, -.1), (.02, 64, .6, .1), (.20, 65, 1, .1), (.22, 58, .6, -.1)], thumps=((0, .5), (.20, .7))),
    'question': dict(db=-26, len=1.4, notes=[(0, 74, .8, -.2), (.14, 78, .7, 0), (.30, 83, .9, .2)]),
    'plugged in': dict(db=-26, len=1.1, notes=[(0, 74, .9, -.2), (.12, 81, 1, .2)], thumps=((.12, .35),)),
    'unplugged': dict(db=-26, len=1.1, notes=[(0, 81, .9, .2), (.12, 74, 1, -.2)], thumps=((.12, .35),)),
    'device trouble': dict(db=-25, len=1.2, notes=[(0, 74, .9, 0), (.13, 73, .9, 0), (.26, 68, 1, 0)], thumps=((.26, .4),)),
    'empty bin': dict(db=-25, len=1.3, notes=[(.62, 81, .30, .2), (.70, 86, .35, -.1)], paper=.62, thumps=((.60, .8),)),
    'low battery': dict(db=-25, len=1.6, notes=[(0, 78, .9, 0), (.22, 73, .8, 0), (.44, 69, .7, 0)]),
    'print done': dict(db=-26, len=1.5, notes=[(0, 74, .7, -.3), (.09, 78, .7, -.1), (.18, 81, .7, .1), (.32, 86, .9, .3)]),
}
FLAVORS = ('glass', 'wood', 'moon')
PICKS = dict.fromkeys(SOUNDS, 'wood')  # Josh's picks, 2026-12-31


def loud(x):
    h = int(.3 * SR)
    p = (x ** 2).mean(1)
    c = np.concatenate([[0], np.cumsum(p)])
    return 10 * np.log10(((c[h:] - c[:-h]) / h).max())


def make(name, flavor):
    s = SOUNDS[name]
    rng = np.random.default_rng(zlib.crc32(f'{name}/{flavor}'.encode()))
    n = int((s['len'] + .25) * SR)
    out = np.zeros((n, 2))

    def add(x, t, g, side=0):
        i = int(t * SR)
        x = x[:n - i]
        out[i:i + len(x), 0] += x * g * np.sqrt((1 - side) / 2)
        out[i:i + len(x), 1] += x * g * np.sqrt((1 + side) / 2)
    for t, m, g, side in s['notes']:
        add(tone(flavor, m, s['len'] - t, rng), t, g, side)
    if 'pad' in s:
        ms, t, d, rise = s['pad']
        add(pad(ms, d, rise), t, {'glass': 1.0, 'wood': .75, 'moon': 1.3}[flavor])
    for t, g in s.get('thumps', ()):
        add(thump(), t, g * 1.1)
    if 'paper' in s:
        add(paper(s['paper'], rng), 0, {'glass': .8, 'wood': .7, 'moon': .55}[flavor])
    # everybody in one small soft room
    r = span(.9)
    ir = rng.normal(0, 1, (len(r), 2)) * np.exp(-r * 6.5)[:, None]
    ir = sosfilt(butter(2, 3000, 'low', fs=SR, output='sos'), ir, axis=0)
    ir /= np.sqrt((ir ** 2).sum(0))
    out += .24 * np.stack([fftconvolve(out[:, c], ir[:, c])[:n] for c in (0, 1)], 1)
    out = sosfilt(butter(1, 7000, 'low', fs=SR, output='sos'), out, axis=0)
    out = sosfilt(butter(2, 45, 'high', fs=SR, output='sos'), out, axis=0)
    out *= np.clip((n - np.arange(n)) / (.3 * SR), 0, 1)[:, None] ** 1.5
    for _ in range(5):
        out = np.tanh(out * 10 ** ((s['db'] - loud(out)) / 20) / .85) * .85
    return out


def main():
    if len(sys.argv) < 2:
        folder = Path(__file__).resolve().parents[2] / 'sounds'
        for name, flavor in PICKS.items():
            x = make(name, flavor)
            wavfile.write(folder / f'PawOS_{name.title().replace(" ", "_")}.wav', SR, (x * 32767).round().astype('int16'))
        return
    folder = Path(sys.argv[1])
    folder.mkdir(parents=True, exist_ok=True)
    for name in SOUNDS:
        for flavor in FLAVORS:
            x = make(name, flavor)
            wavfile.write(folder / f'{name.replace(" ", "-")}-{flavor}.wav', SR, (x * 32767).round().astype('int16'))
            print(f'{name:15} {flavor:6} {loud(x):6.1f} dB  peak {20 * np.log10(np.abs(x).max()):5.1f}  start {np.abs(x[:20]).max():.4f}')


if __name__ == '__main__':
    main()
