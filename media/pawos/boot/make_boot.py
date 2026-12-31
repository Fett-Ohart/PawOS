#!/usr/bin/env python3
"""Draws the PawOS loading, shutdown and setup-text pictures.

    python3 make_boot.py

The boot screen has 640x480 pixels and 16 colors for everything on it, so all
pictures here share one palette. Color 0 is the background, color 15 is white.
Needs Python 3 with Pillow and numpy.
"""
import math, struct
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw, ImageFont

HERE = Path(__file__).resolve().parent
OUT = HERE.parents[2] / 'ntoskrnl' / 'inbv' / 'resources'
BADGE = Image.open(HERE.parent / 'art' / 'badge-midnight-rune.png').convert('RGBA')
NIGHT, TEAL, PINK, WHITE = (13, 8, 32), (125, 245, 226), (255, 79, 154), (255, 255, 255)
DIM = (52, 40, 86)
S = 8
TOES = [(-66, -20, 20, 29, -22), (-25, -60, 21.5, 31, -7), (25, -60, 21.5, 31, 7), (66, -20, 20, 29, 22)]
PAD = [(0, -14), (26, -14, 34, 8, 47, 22), (62, 40, 50, 67, 27, 66), (14, 66, 10, 62, 0, 62), (-10, 62, -14, 66, -27, 66),
       (-50, 67, -62, 40, -47, 22), (-34, 8, -26, -14, 0, -14)]


def font(size, weight):
    f = ImageFont.truetype(str(HERE.parent / 'fonts' / 'Nunito.ttf'), size)
    f.set_variation_by_axes([weight])
    return f


def paw(size, color, turn=0):
    """The plain PawOS paw print; turn=90 makes it walk to the right."""
    im = Image.new('L', (size * S, size * S))
    d = ImageDraw.Draw(im)
    k, c = size * S / 190, size * S / 2
    t = math.radians(turn)
    at = lambda x, y: (c + ((x) * math.cos(t) - (y + 12) * math.sin(t)) * k, c + ((x) * math.sin(t) + (y + 12) * math.cos(t)) * k)
    for x, y, rx, ry, r in TOES:
        r = math.radians(r)
        pts = [(rx * math.cos(a), ry * math.sin(a)) for a in np.linspace(0, 2 * math.pi, 60)]
        d.polygon([at(x + px * math.cos(r) - py * math.sin(r), y + px * math.sin(r) + py * math.cos(r)) for px, py in pts], 255)
    pts, (x0, y0) = [], PAD[0]
    for x1, y1, x2, y2, x3, y3 in PAD[1:]:
        for u in np.linspace(0, 1, 20):
            v = 1 - u
            pts.append(at(v**3 * x0 + 3 * v * v * u * x1 + 3 * v * u * u * x2 + u**3 * x3,
                          v**3 * y0 + 3 * v * v * u * y1 + 3 * v * u * u * y2 + u**3 * y3))
        x0, y0 = x3, y3
    d.polygon(pts, 255)
    out = Image.new('RGB', (size, size), NIGHT)
    out.paste(color, (0, 0, size, size), im.resize((size, size), Image.LANCZOS))
    return out


def word(d, x, y, size, paw_color=TEAL, os_color=PINK, center=True):
    a, b = font(size, 900), font(size, 300)
    w = d.textlength('Paw', a) - 1
    if center:
        x -= (w + d.textlength('OS', b)) / 2
    d.text((x, y), 'Paw', paw_color, a)
    d.text((x + w, y), 'OS', os_color, b)


def curve(p):
    """A soft line through all the points."""
    q, out = [p[0]] + p + [p[-1]], []
    for a, b, c, d in zip(q, q[1:], q[2:], q[3:]):
        for u in np.linspace(0, 1, 12):
            out.append(tuple(.5 * (2 * b[i] + (c[i] - a[i]) * u + (2 * a[i] - 5 * b[i] + 4 * c[i] - d[i]) * u * u +
                                   (3 * b[i] - a[i] - 3 * c[i] + d[i]) * u**3) for i in (0, 1)))
    return out


def logo(hat):
    im = Image.new('RGB', (300, 280), NIGHT)
    b = BADGE.resize((188, 188), Image.LANCZOS)
    im.paste(b, (56, 14), b)
    if hat:
        k = 6
        h = Image.new('RGBA', (300 * k, 280 * k))
        d = ImageDraw.Draw(h)
        P = lambda pts: [(x * k, y * k) for x, y in pts]
        d.polygon(P(curve([(82, 62), (96, 34), (122, 12), (152, 5), (184, 8), (212, 24), (232, 52), (238, 78)]) +
                    curve([(226, 80), (216, 58), (203, 48), (206, 60)])), PINK + (255,))
        d.line(P(curve([(150, 14), (180, 24), (204, 48)])), (190, 40, 110, 255), 3 * k, joint='curve')
        d.line(P(curve([(80, 66), (108, 48), (142, 41), (176, 44), (206, 60)])), WHITE + (255,), 17 * k, joint='curve')
        for x, y, r in ((80, 66, 8.5), (206, 60, 8.5), (232, 84, 12)):
            d.ellipse(((x - r) * k, (y - r) * k, (x + r) * k, (y + r) * k), WHITE + (255,))
        h = h.resize((300, 280), Image.LANCZOS)
        im.paste(h, (0, 0), h)
    word(ImageDraw.Draw(im), 150, 202, 60)
    return im


def text(lines, size, color, weight=700, width=None):
    f = font(size, weight)
    m = ImageDraw.Draw(Image.new('RGB', (1, 1)))
    w = width or int(max(m.textlength(l, f) for l in lines)) + 4
    im = Image.new('RGB', (w + w % 2, (size + 5) * len(lines)), NIGHT)
    d = ImageDraw.Draw(im)
    for i, l in enumerate(lines):
        d.text((im.width / 2, i * (size + 5)), l, color, f, anchor='ma')
    return im


def save(name, im, pal):
    """16 colors, not packed, nearest color for every pixel."""
    a = np.asarray(im).astype(int)
    save_indexed(name, ((a[:, :, None] - np.array(pal)[None, None]) ** 2 * [3, 6, 2]).sum(-1).argmin(-1), pal)


def save_indexed(name, idx, pal):
    h, w = idx.shape
    idx = np.pad(idx, ((0, 0), (0, -w % 8)))[::-1].astype('uint8')
    data = (idx[:, ::2] << 4 | idx[:, 1::2]).tobytes()
    table = b''.join(struct.pack('4B', b, g, r, 0) for r, g, b in pal)
    (OUT / name).write_bytes(struct.pack('<2sIHHI', b'BM', 118 + len(data), 0, 0, 118) +
                             struct.pack('<IiiHHIIiiII', 40, w, h, 1, 4, 0, len(data), 2835, 2835, 16, 16) + table + data)


def main():
    pics = {'logo.bmp': logo(False), 'logo_xmas.bmp': logo(True)}
    steps = Image.new('RGB', (234, 32), NIGHT)
    for i in range(8):
        steps.paste(paw(24, DIM, 90), (i * 30, 0 if i % 2 else 8))
    pics['progress.bmp'] = steps
    pics['paw.bmp'] = paw(24, PINK, 90)
    pics['copyright.bmp'] = text(['by Rune Paw', 'Built on ReactOS. Copyright 1996-2026 ReactOS Team & Contributors'], 13, (150, 138, 190))
    pics['shutdown.bmp'] = text(['It is now safe to turn off your computer.'], 15, WHITE, width=340)
    y, x = np.mgrid[0:6, 0:640]
    glow = np.exp(-((x - 200) / 70.) ** 2)[..., None] * (np.array(TEAL) - NIGHT) + np.exp(-((x - 330) / 60.) ** 2)[..., None] * (np.array(PINK) - NIGHT)
    pics['line.bmp'] = Image.fromarray((np.array(NIGHT) + glow * np.array([.25, .7, 1, 1, .7, .25])[:, None, None]).clip(0, 255).astype('uint8'))

    # pick the 16 colors: four fixed ones, the rest from what the logos need
    sheet = Image.new('RGB', (600, 280), NIGHT)
    sheet.paste(pics['logo.bmp'], (0, 0))
    sheet.paste(pics['logo_xmas.bmp'], (300, 0))
    fixed = [NIGHT, WHITE, TEAL, PINK, DIM, (150, 138, 190)]
    px = np.asarray(sheet).reshape(-1, 3).astype(float)
    px = px[np.min([((px - c) ** 2).sum(1) for c in fixed], 0) > 500]
    c = np.asarray(Image.fromarray(px[None].astype('uint8')).quantize(10, Image.MEDIANCUT).convert('RGB')).reshape(-1, 3)
    c = np.unique(c, axis=0).astype(float)
    for _ in range(12):  # settle the ten free colors
        near = ((px[:, None] - c[None]) ** 2).sum(-1).argmin(1)
        c = np.array([px[near == i].mean(0) if (near == i).any() else c[i] for i in range(len(c))])
    rest = [tuple(int(v) for v in k) for k in c]
    pal = [NIGHT] + (fixed[2:] + rest + [NIGHT] * 16)[:14] + [WHITE]
    for name, im in pics.items():
        save(name, im, pal)

    # setup and disk check text screen. The kernel fills the page with color 6 or 7 and the foot with color 1
    pal = [(0, 0, 0)] + [(29, 16, 57)] * 7 + [(29, 16, 57)] + [NIGHT] * 6 + [WHITE]
    pal[1], pal[2], pal[3], pal[4], pal[5], pal[6] = (47, 30, 85), TEAL, PINK, (90, 68, 136), (39, 80, 100), (29, 16, 57)
    pal[8], pal[9] = (110, 30, 85), (75, 150, 150)
    head = Image.new('RGB', (640, 55), pal[1])
    head.paste(pal[4], (0, 53, 640, 55))
    d = ImageDraw.Draw(head)
    word(d, 512, 5, 34, center=False)
    save('hwksta.bmp', head, pal)
    foot = Image.new('RGB', (640, 3), pal[4])
    save('fwksta.bmp', foot, pal)
    save('hserver.bmp', head, pal)
    save('fserver.bmp', foot.crop((0, 0, 640, 2)), pal)


if __name__ == "__main__":
    main()
