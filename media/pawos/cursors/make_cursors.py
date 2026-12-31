#!/usr/bin/env python3
"""Draws the mouse pointers for big screens and adds them to the .cur files in user32.

    python3 make_cursors.py            the 32 pixel pointers in the files stay as they are
    python3 make_cursors.py --sheet F  only draws an overview picture into F

All numbers are for a 32 pixel pointer and follow the shapes of the old ones.
Needs Python 3 with Pillow and numpy.
"""
import math, struct, sys
from pathlib import Path
import numpy as np
from PIL import Image, ImageChops, ImageDraw, ImageFilter

FILES = Path(__file__).resolve().parents[3] / 'win32ss' / 'user' / 'user32' / 'resources'
SIZES = (48, 64, 96)
S = 32  # drawn 1024 pixels wide, then shrunk
BLACK, WHITE = (0, 0, 0, 255), (255, 255, 255, 255)


def outlined(d, points, fill=WHITE, line=BLACK, width=1.0):
    p = [(x * S, y * S) for x, y in points]
    d.polygon(p, fill)
    d.line(p + p[:2], line, round(width * S), joint='curve')


def ring(im, body, width, color):
    """color all around a shape, width units wide."""
    a = body.getchannel('A')
    n = max(3, int(width * S) * 2 + 1)
    small = a.resize((a.width // 4, a.height // 4), Image.BOX).filter(ImageFilter.MaxFilter(n // 4 // 2 * 2 + 1))
    fat = small.resize(a.size, Image.BICUBIC).point(lambda v: 255 if v > 127 else 0)
    im.paste(color, (0, 0), fat)
    im.alpha_composite(body)


def arrow(im):
    d = ImageDraw.Draw(im)
    outlined(d, [(2.4, 2.4), (2.4, 17.2), (5.7, 14.1), (8.9, 21.0), (11.9, 19.6), (8.8, 12.9), (13.2, 12.6)], width=1.05)


def hand(im):
    body = Image.new('RGBA', im.size)
    d = ImageDraw.Draw(body)
    def finger(x0, y0, x1, y1, w):
        d.line((x0 * S, y0 * S, x1 * S, y1 * S), WHITE, round(w * S))
        for x, y in ((x0, y0), (x1, y1)):
            r = w / 2
            d.ellipse(((x - r) * S, (y - r) * S, (x + r) * S, (y + r) * S), WHITE)
    finger(8.9, 4.2, 8.9, 14, 2.5)
    for x, y in ((11.9, 10.2), (14.6, 11.0), (17.1, 12.2)):
        finger(x, y, x, 16, 2.5)
    finger(4.6, 13.4, 8.4, 18.4, 2.5)
    d.polygon([(x * S, y * S) for x, y in ((7.6, 13), (18.3, 13), (18.3, 17.5), (16.8, 23.2), (9.2, 23.2), (6.6, 18.6))], WHITE)
    ring(im, body, .95, BLACK)
    d = ImageDraw.Draw(im)
    for x in (10.4, 13.25, 15.85):
        d.line((x * S, 11.2 * S, x * S, 14.6 * S), BLACK, round(.55 * S))


def double(im, angle, size=9.2, head=3.6, center=(15.5, 15.5)):
    """A double arrow, black with a white rim."""
    body = Image.new('RGBA', im.size)
    d = ImageDraw.Draw(body)
    c, s = math.cos(math.radians(angle)), math.sin(math.radians(angle))
    t = lambda pts: [((center[0] + x * c - y * s) * S, (center[1] + x * s + y * c) * S) for x, y in pts]
    d.polygon(t([(-size, 0), (-size + head, -head), (-size + head, -.75), (size - head, -.75), (size - head, -head),
                 (size, 0), (size - head, head), (size - head, .75), (-size + head, .75), (-size + head, head)]), BLACK)
    ring(im, body, .95, WHITE)


def cross4(im):
    body = Image.new('RGBA', im.size)
    d = ImageDraw.Draw(body)
    for a in (0, 90, 180, 270):
        c, s = round(math.cos(math.radians(a))), round(math.sin(math.radians(a)))
        t = lambda pts: [((15.5 + x * c - y * s) * S, (15.5 + x * s + y * c) * S) for x, y in pts]
        d.polygon(t([(9.6, 0), (6.4, 3.2), (6.4, .7), (-1, .7), (-1, -.7), (6.4, -.7), (6.4, -3.2)]), BLACK)
    ring(im, body, .95, WHITE)


def glass(im, x=16, y=16, f=1.0):
    d = ImageDraw.Draw(im)
    p = lambda pts: [((x + a * f), (y + b * f)) for a, b in pts]
    outlined(d, p([(-5, -9), (5, -9), (5, -5.2), (.9, -.4), (.9, .4), (5, 5.2), (5, 9), (-5, 9), (-5, 5.2), (-.9, .4), (-.9, -.4), (-5, -5.2)]), width=.95 * f ** .5)
    for v in (-9.4, 9.4):
        outlined(d, p([(-6.2, v - .8), (6.2, v - .8), (6.2, v + .8), (-6.2, v + .8)]), width=.8 * f ** .5)
    grey = (120, 120, 130, 255)
    d.polygon([(a * S, b * S) for a, b in p([(-3.2, -4.6), (3.2, -4.6), (0, -1)])], grey)
    d.polygon([(a * S, b * S) for a, b in p([(-3.6, 7.8), (3.6, 7.8), (0, 3.6)])], grey)


def plus(im):
    d = ImageDraw.Draw(im)
    a, b, x, y = 1.15, 3.1, 14.1, 13.0
    pts = [(x + u, y + v) for u, v in ((-a, -b), (a, -b), (a, -a), (b, -a), (b, a), (a, a), (a, b), (-a, b), (-a, a), (-b, a), (-b, -a), (-a, -a))]
    outlined(d, pts, (120, 214, 140, 255), (30, 74, 42, 255), .8)


def disc(im):
    d = ImageDraw.Draw(im)
    o = lambda r, f, l=None, w=.5: d.ellipse(((16 - r) * S, (6 - r) * S, (16 + r) * S, (6 + r) * S), f, l, round(w * S))
    o(5.4, (226, 226, 232, 255), (120, 120, 130, 255)); o(3.8, (240, 240, 246, 255)); o(1.7, (170, 170, 180, 255)); o(.8, (255, 255, 255, 255))


def question(im):
    body = Image.new('RGBA', im.size)
    d = ImageDraw.Draw(body)
    w = round(2.5 * S)
    d.arc((14.6 * S, 11 * S, 23.6 * S, 20 * S), 180, 65, BLACK, w)
    d.line((20.6 * S, 18.4 * S, 18.7 * S, 21.4 * S, 18.7 * S, 23.6 * S), BLACK, round(2.4 * S), joint='curve')
    d.ellipse((17.2 * S, 25 * S, 20.2 * S, 28 * S), BLACK)
    ring(im, body, .8, WHITE)


def beam(im):
    body = Image.new('RGBA', im.size)
    d = ImageDraw.Draw(body)
    w = round(1.0 * S)
    d.line((6.5 * S, 3.2 * S, 6.5 * S, 16.8 * S), BLACK, w)
    for y, v in ((2.6, 1), (17.4, -1)):
        d.arc((2.6 * S, (y - 1) * S, 7 * S, (y + 1) * S), *((270, 90) if 0 else (180, 360) if v < 0 else (0, 180)), BLACK, 1)
        d.line((3.2 * S, y * S, 5.6 * S, y * S, 6.5 * S, (y + .8 * v) * S, 7.4 * S, y * S, 9.8 * S, y * S), BLACK, w, joint='curve')
    clean = Image.new('RGBA', im.size)
    clean.paste(body, (0, 0), body)
    ring(im, clean, .55, (255, 255, 255, 235))


def crosshair(im):
    body = Image.new('RGBA', im.size)
    d = ImageDraw.Draw(body)
    d.line((3 * S, 11.5 * S, 20 * S, 11.5 * S), BLACK, S)
    d.line((11.5 * S, 3 * S, 11.5 * S, 20 * S), BLACK, S)
    ring(im, body, .5, (255, 255, 255, 235))


def target(im):
    d = ImageDraw.Draw(im)
    for m, c in ((0, WHITE), (1, BLACK), (2, WHITE), (6, BLACK), (7, WHITE)):
        d.rectangle(((1 + m) * S, (2 + m * .9) * S, (17 - m) * S - 1, (16 - m * .9) * S - 1), c)


def no(im):
    body = Image.new('RGBA', im.size)
    d = ImageDraw.Draw(body)
    d.ellipse((1.4 * S, 3.4 * S, 18.6 * S, 20.6 * S), None, BLACK, round(2.1 * S))
    d.line((4.4 * S, 6.4 * S, 15.6 * S, 17.6 * S), BLACK, round(2.1 * S))
    ring(im, body, .95, WHITE)


def pen(im):
    d = ImageDraw.Draw(im)
    def bar(a, b, w0, w1, fill):
        dx, dy = b[0] - a[0], b[1] - a[1]
        n = math.hypot(dx, dy)
        nx, ny = -dy / n, dx / n
        outlined(d, [(a[0] + nx * w0, a[1] + ny * w0), (b[0] + nx * w1, b[1] + ny * w1), (b[0] - nx * w1, b[1] - ny * w1), (a[0] - nx * w0, a[1] - ny * w0)], fill, width=.7)
    bar((.9, .9), (4, 4.6), .25, 1.4, (70, 70, 78, 255))
    bar((4, 4.6), (12, 12.6), 1.4, 2.6, (240, 240, 246, 255))
    bar((12, 12.6), (24, 25), 2.6, 1.8, (44, 44, 50, 255))
    bar((24, 25), (26.4, 27.6), 1.5, .9, (200, 200, 208, 255))


def up(im):
    body = Image.new('RGBA', im.size)
    d = ImageDraw.Draw(body)
    d.polygon([(x * S, y * S) for x, y in ((15.5, 5.2), (19.6, 9.6), (16.3, 9.6), (16.3, 23), (14.7, 23), (14.7, 9.6), (11.4, 9.6))], BLACK)
    ring(im, body, .95, WHITE)


DRAW = {
    'normal': [arrow], 'appstarting': [arrow, lambda im: glass(im, 20.5, 20.5, .52)], 'cdautostart': [arrow, disc],
    'dragobject': [arrow, plus], 'help': [arrow, question], 'hand': [hand], 'ibeam': [beam], 'cross': [crosshair], 'icon': [target], 'no': [no],
    'pen': [pen], 'size': [cross4], 'sizeall': [cross4], 'sizenesw': [lambda im: double(im, -45)], 'sizenwse': [lambda im: double(im, 45)],
    'sizens': [lambda im: double(im, 90)], 'sizewe': [lambda im: double(im, 0)], 'up': [up], 'wait': [glass],
}


def draw(name):
    im = Image.new('RGBA', (32 * S, 32 * S))
    for f in DRAW[name]:
        part = Image.new('RGBA', im.size)
        f(part)
        im.alpha_composite(part)
    a = im.getchannel('A').resize((256, 256), Image.BOX)
    dark = ImageChops.offset(a, 8, 8)
    dark.paste(0, (0, 0, 256, 8)); dark.paste(0, (0, 0, 8, 256))
    dark = dark.filter(ImageFilter.GaussianBlur(7)).point(lambda v: v * 38 // 100).resize(im.size, Image.BILINEAR)
    out = Image.new('RGBA', im.size)
    out.putalpha(dark)
    out.alpha_composite(im)
    return out


def main():
    if '--sheet' in sys.argv:
        sheet = Image.new('RGB', (10 * 110, 4 * 110), (120, 130, 170))
        for i, n in enumerate(DRAW):
            for size, dy in ((96, 0),):
                im = draw(n).convert('RGBa').resize((size, size), Image.BOX).convert('RGBA')
                sheet.paste(im, (i % 10 * 110, i // 10 * 110 + dy), im)
        sheet.crop((0, 0, 1100, 220)).save(sys.argv[-1])
        return
    for n in DRAW:
        f = FILES / f'ocr_{n}.cur'
        b = f.read_bytes()
        count = struct.unpack('<H', b[4:6])[0]
        old = [struct.unpack('<BBBBHHII', b[6 + 16 * i:22 + 16 * i]) for i in range(count)]
        parts = [(w, x, y, b[at:at + size]) for w, _, _, _, x, y, size, at in old if w not in SIZES]
        hot = parts[0][1:3]
        big = draw(n)
        for s in SIZES:
            a = np.asarray(big.convert('RGBa').resize((s, s), Image.BOX).convert('RGBA'))[::-1]
            mask = np.packbits(a[..., 3] < 128, axis=1)
            mask = np.pad(mask, ((0, 0), (0, -mask.shape[1] % 4)))
            head = struct.pack('<IiiHHIIiiII', 40, s, s * 2, 1, 32, 0, s * s * 4 + mask.size, 0, 0, 0, 0)
            parts.append((s, round((hot[0] + .4) * s / 32), round((hot[1] + .4) * s / 32), head + a[..., [2, 1, 0, 3]].tobytes() + mask.tobytes()))
        out, at = struct.pack('<HHH', 0, 2, len(parts)), 6 + 16 * len(parts)
        for w, x, y, data in parts:
            out += struct.pack('<BBBBHHII', w, w, 0, 0, x, y, len(data), at)
            at += len(data)
        f.write_bytes(out + b''.join(p[3] for p in parts))
    print(len(DRAW), 'pointers')


if __name__ == '__main__':
    main()
