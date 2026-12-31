#!/usr/bin/env python3
"""Draws the pieces of the full color boot animation: sky, glass paw, name, paw prints, and the star chart.

    python3 make_fx.py

Writes ntoskrnl/inbv/resources/bootfx.bin (the pictures) and ntoskrnl/inbv/bootfxdata.h (where they are, and the stars).
ntoskrnl/inbv/bootfx.c plays it. All sizes are for a 1920x1080 screen, positions count from its center.
Needs Python 3 with Pillow, numpy and scipy.
"""
import math
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw
from scipy.ndimage import gaussian_filter as blur, distance_transform_edt as inside
import make_boot as B

W, H = 1920, 1080
CX, CY, K = 960, 405, 2.45
rng = np.random.default_rng(12)
col = lambda s: np.array([int(s[i:i + 2], 16) / 255 for i in (1, 3, 5)], np.float32)
show = lambda f: np.clip(np.clip(1 - np.exp(-1.35 * np.maximum(f, 0)), 0, 1) ** .96 * 1.06, 0, 1)
yy, xx = np.mgrid[0:H, 0:W].astype(np.float32)
blob, table = bytearray(), []


def keep(name, a, scale=255):
    a = np.asarray(a)
    a = a[..., None] if a.ndim == 2 else a
    a = np.clip(a * scale + .5, 0, 255).astype(np.uint8)
    if a.shape[2] == 3:
        a = a[..., ::-1]  # blue first, like the screen
    table.append((name, len(blob), a.shape[1], a.shape[0], a.shape[2]))
    blob.extend(a.tobytes())


def small(a, k):
    h, w = a.shape[0] // k * k, a.shape[1] // k * k
    a = a[:h, :w]
    return a.reshape(h // k, k, w // k, k, -1).mean((1, 3)).squeeze()


def sky():
    """The wallpaper's sky, a bit wider than the screen so that it can drift."""
    g = {}
    src = (B.HERE.parent / 'wallpaper' / 'src' / 'night.py').read_text().split('# paw constellation')[0]
    src = src.replace('W,H=1600,1200', f'W,H={W + 320},{H}').replace('hor=int(H*.70)', 'hor=int(H*1.02)')
    a, b = src.index('for sd,cy'), src.index('stars=np.zeros')
    exec(src[:a], g)
    base = g['sky'].copy()
    exec(src[a:b], g)
    aur = g['sky'] - base
    k = np.clip((np.arange(H) / H - .72) / .14, 0, 1)[:, None, None]
    return base, aur * (1 - k) + blur(aur, (34, 10, 0)) * k


def shapes():
    out = []
    for x, y, rx, ry, r in B.TOES:
        r = math.radians(r)
        out.append([(x + rx * math.cos(a) * math.cos(r) - ry * math.sin(a) * math.sin(r),
                     y + rx * math.cos(a) * math.sin(r) + ry * math.sin(a) * math.cos(r))
                    for a in np.linspace(0, 2 * math.pi, 72, endpoint=False)])
    pad, (x0, y0) = [], B.PAD[0]
    for x1, y1, x2, y2, x3, y3 in B.PAD[1:]:
        for u in np.linspace(0, 1, 24, endpoint=False):
            v = 1 - u
            pad.append((v**3 * x0 + 3 * v * v * u * x1 + 3 * v * u * u * x2 + u**3 * x3,
                        v**3 * y0 + 3 * v * v * u * y1 + 3 * v * u * u * y2 + u**3 * y3))
        x0, y0 = x3, y3
    return [[(CX + K * x, CY + K * (y - 4)) for x, y in s] for s in out + [pad]]


def glass(paw):
    color, alpha = np.zeros((H, W, 3), np.float32), np.zeros((H, W), np.float32)
    for s in paw:
        im = Image.new('L', (W * 2, H * 2))
        ImageDraw.Draw(im).polygon([(x * 2, y * 2) for x, y in s], fill=255)
        m = np.asarray(im.resize((W, H), Image.BOX), np.float32) / 255
        x0, x1 = min(p[0] for p in s), max(p[0] for p in s)
        y0, y1 = min(p[1] for p in s), max(p[1] for p in s)
        d, v, r = inside(m > .5).astype(np.float32), np.clip((yy - y0) / (y1 - y0), 0, 1), min(x1 - x0, y1 - y0)
        c = (col('#7ff7e4') * (1 - v[..., None]) + col('#0f6f86') * v[..., None]) * .92
        c += np.exp(-d / (r * .045))[..., None] * col('#b8fff2') * .55                      # bright rim
        c += (np.clip((v - .55) / .45, 0, 1)**2 * np.exp(-((xx - (x0 + x1) / 2) / (r * .34))**2))[..., None] * col('#45f0d8') * .55
        hx, hy = (x0 + x1) / 2 - r * .03, y0 + (y1 - y0) * .27                              # soft gloss on top
        e = ((xx - hx) / ((x1 - x0) * .36))**2 + ((yy - hy) / ((y1 - y0) * .21))**2
        c += (np.clip((1.05 - e) / .35, 0, 1) * np.clip(1.15 - (yy - (hy - (y1 - y0) * .21)) / ((y1 - y0) * .42), 0, 1) * .42)[..., None]
        near = m > 0
        color[near], alpha[near] = c[near], np.maximum(alpha, m)[near]
    halo = blur(alpha, 16) * .34 + blur(alpha, 60) * .42
    for _ in range(12):  # carry the color past the edge, so that shrinking it doesn't pull in black
        grown = np.stack([blur(color[..., i], 2) for i in range(3)], -1) / np.maximum(blur((color.max(-1) > 0).astype(np.float32), 2), 1e-3)[..., None]
        hole = color.max(-1) <= 0
        color[hole] = grown[hole]
    return color, alpha, halo


def santa_hat():
    """The holiday hat, soft and a bit fluffy. Same shape as the one on the badge (make_boot.py)."""
    fur = np.random.default_rng(24)
    P = lambda pts: [((CX + (x - 157) * 2.3) * 2, (236 + (y - 57) * 2.3) * 2) for x, y in pts]
    def mask(draw):
        im = Image.new('L', (W * 2, H * 2))
        draw(ImageDraw.Draw(im))
        return np.asarray(im.resize((W, H), Image.BOX), np.float32) / 255
    def puff(m, r, rough):
        """Rounds a flat shape: light from the top left."""
        z = np.sqrt(1 - (1 - np.clip(inside(m > .5) / r, 0, 1))**2) * r
        z = blur(z, 1.5) + blur(fur.normal(size=m.shape), 1.6) * rough
        gy, gx = np.gradient(z)
        return np.clip((.5 * gx + .7 * gy + .62) / np.sqrt(1 + gx**2 + gy**2), 0, 1.15)
    cone = mask(lambda d: d.polygon(P(B.curve([(82, 62), (96, 34), (122, 12), (152, 5), (184, 8), (212, 24), (232, 52), (238, 78)]) +
                                      B.curve([(226, 80), (218, 62), (206, 54)]) +
                                      B.curve([(80, 66), (108, 48), (142, 41), (176, 44), (206, 60)])[::-1]), fill=255))
    fold = blur(mask(lambda d: d.line(P(B.curve([(150, 14), (180, 24), (204, 48)])), 255, 12)), 2.5)
    brim = mask(lambda d: (d.line(P(B.curve([(80, 66), (108, 48), (142, 41), (176, 44), (206, 60)])), 255, int(18 * 4.6), joint='curve'),
                           [d.ellipse((*[c - 9 * 4.6 for c in q], *[c + 9 * 4.6 for c in q]), fill=255) for q in P([(80, 66), (206, 60)])]))
    pom = mask(lambda d: [d.ellipse((*[c - 13 * 4.6 for c in q], *[c + 13 * 4.6 for c in q]), fill=255) for q in P([(233, 85)])])
    c = col('#ff3f8e') * (.42 + .75 * puff(cone, 46, 0))[..., None] * (1 - .45 * fold[..., None])
    a = cone
    shade = np.roll(blur(np.maximum(brim, pom), 5), 7, 0)
    c = c * (1 - .5 * shade[..., None])
    for m, r in ((brim, 20), (pom, 30)):
        fuzzy = np.clip((blur(m, 1.2) + blur(fur.normal(size=m.shape), .9) * .55 * (blur(m, 2) * (1 - blur(m, 2)) * 4) - .32) / .36, 0, 1)
        f = (col('#b9b4e4') + (col('#ffffff') - col('#b9b4e4')) * np.clip(puff(m, r, 1.1), 0, 1)[..., None])
        c, a = c * (1 - fuzzy[..., None]) + f * fuzzy[..., None], np.maximum(a, fuzzy)
    for _ in range(4):
        g = blur(a, 1.5)[..., None]
        c = np.where(a[..., None] > .02, c, np.stack([blur(c[..., i] * a, 1.5) for i in range(3)], -1) / np.maximum(g, 1e-3))
    return np.clip(c, 0, 1), a


def letters(items):
    im = Image.new('L', (W * 2, H * 2))
    out = np.zeros((H, W), np.float32)
    for t, x, y, size, weight, anchor, strength in items:
        im.paste(0, (0, 0, W * 2, H * 2))
        ImageDraw.Draw(im).text((x * 2, y * 2), t, 255, B.font(size * 2, weight), anchor=anchor)
        out += np.asarray(im.resize((W, H), Image.LANCZOS), np.float32) / 255 * strength
    return out


def main():
    base, aur = sky()
    keep('SKY', small(show(.62 * (base + aur * .85)), 4), 255 * 2)
    vig = 1 - .55 * np.clip(np.hypot((xx - CX) / (W * .62), (yy - H * .46) / (H * .72)), 0, 1)**2
    keep('SHADE', small(vig * (1 - .55 * np.exp(-(((xx - CX) / 470)**2 + ((yy - CY) / 330)**2))), 8))

    paw = shapes()
    color, alpha, halo = glass(paw)
    box = (720, 160, 1200, 640)
    cut = lambda a, b=box: a[b[1]:b[3], b[0]:b[2]]
    keep('GLASS', small(cut(show(color * .95)), 2))
    keep('GLASS_ALPHA', cut(alpha))
    big = (480, 0, 1440, 880)
    keep('HALO', small(cut(show(halo), big), 8))

    hat, hat_alpha = santa_hat()
    top = (760, 90, 1200, 340)
    keep('HAT', small(cut(hat, top), 2))
    keep('HAT_ALPHA', cut(hat_alpha, top))

    size, line = 132, 762
    w1, w2 = B.font(size * 4, 900).getlength('Paw') / 4, B.font(size * 4, 300).getlength('OS') / 4
    left = CX - (w1 + w2) / 2
    p, o = letters([('Paw', left, line, size, 900, 'ls', 1)]), letters([('OS', left + w1, line, size, 300, 'ls', 1)])
    name = (640, 640, 1280, 800)
    keep('PAW_TEXT', cut(p, name))
    keep('OS_TEXT', cut(o, name))
    wide = (560, 560, 1360, 880)
    keep('PAW_GLOW', small(cut(blur(p, 18), wide), 8))
    keep('OS_GLOW', small(cut(blur(o, 14), wide), 8))
    credit = (640, 955, 1280, 1035)
    keep('CREDIT', cut(letters([('by Rune Paw', CX, 985, 26, 700, 'ms', .75),
                                ('Built on ReactOS. Copyright 1996-2026 ReactOS Team & Contributors', CX, 1022, 19, 600, 'ms', .5)]), credit))

    q = np.asarray(B.paw(100, (255, 255, 255), 90).resize((50, 50), Image.LANCZOS), np.float32).max(-1)
    q = np.pad(np.clip((q - 32) / 223, 0, 1), 19)
    keep('PRINT', q)
    keep('PRINT_GLOW', np.clip(blur(q, 7) * 1.25, 0, 1))
    y, x = np.mgrid[-24:25, -24:25].astype(np.float32)
    d = x * x + y * y
    keep('SPARK', np.clip(np.exp(-d / (2 * 2.2**2)) * 1.0 + np.exp(-d / (2 * 5.7**2)) * .30, 0, 1))
    y, x = np.mgrid[-48:49, -48:49].astype(np.float32)
    keep('FLARE', np.clip((np.exp(-abs(x) / 9 - y**2) + np.exp(-abs(y) / 9 - x**2)) * .8, 0, 1) * np.clip((48 - np.hypot(x, y)) / 12, 0, 1))
    (B.OUT / 'bootfx.bin').write_bytes(blob)

    # the star chart
    pts, edges = [], []
    for i, s in enumerate(paw):
        n, m, first = (6, len(s), len(pts)) if i < 4 else (11, len(s), len(pts))
        o = rng.uniform(0, 1)
        pts += [s[int((j + o + rng.uniform(-.12, .12)) * m / n) % m] if i < 4 else s[int(j * m / n)] for j in range(n)]
        edges += [(first + j, first + (j + 1) % n) for j in range(n)]
    n = len(pts)
    order, ang, far, bend = rng.permutation(n), rng.uniform(0, 2 * math.pi, n), rng.uniform(900, 1250, n), rng.uniform(-.28, .28, n)
    fly = 1900
    leave = [int(350 + 1900 * order[i] / n) for i in range(n)]
    lines = [(a, b, max(leave[a], leave[b]) + fly - 250) for a, b in edges]
    done = max(l[2] for l in lines) + 450
    out = ['/* Pictures and star chart of the PawOS boot animation. Made by media/pawos/boot/make_fx.py, do not edit. */', '', '#pragma once', '',
           f'#define FX_FLY_TIME   {fly}', f'#define FX_LINE_TIME  550', f'#define FX_PAW_DONE   {done}', '',
           'enum { ' + ', '.join('FX_' + t[0] for t in table) + ', FX_PICTURES };', '',
           'static const struct { ULONG Offset; USHORT Width, Height; UCHAR Channels; } FxPictures[FX_PICTURES] =', '{']
    out += [f'    {{{t[1]}, {t[2]}, {t[3]}, {t[4]}}},' for t in table]
    out += ['};', '', f'#define FX_DATA_SIZE  {len(blob)}', '',
            '/* Where each star comes from, where it goes, how far it bends (1/1024), and when it leaves (ms) */',
            'static const struct { SHORT FromX, FromY, ToX, ToY, Bend, Leave; } FxStars[] =', '{']
    out += ['    {%d, %d, %d, %d, %d, %d},' % (round(CX + far[i] * math.cos(ang[i])) - 960, round(CY + 60 + far[i] * .62 * math.sin(ang[i])) - 540,
                                              round(pts[i][0]) - 960, round(pts[i][1]) - 540, round(bend[i] * 1024), leave[i]) for i in range(n)]
    out += ['};', '', '/* Which stars a line joins, and when it starts (ms) */', 'static const struct { UCHAR From, To; USHORT Start; } FxLines[] =', '{']
    out += ['    {%d, %d, %d},' % l for l in lines] + ['};', '', '/* One turn of a sine, 1/1024 */', 'static const SHORT FxSine[256] =', '{']
    s = [round(1024 * math.sin(2 * math.pi * i / 256)) for i in range(256)]
    out += ['    ' + ', '.join(map(str, s[i:i + 16])) + ',' for i in range(0, 256, 16)] + ['};', '']
    (B.OUT.parent / 'bootfxdata.h').write_text('\n'.join(out))
    print('pictures', len(blob), 'bytes; paw done at', done)


if __name__ == '__main__':
    main()
