#!/usr/bin/env python3
"""Draws the PawOS name and badge for the dialogs: "Please wait", log on, shut down, About, the live CD window and Setup.

    python3 make_logos.py          everything
    python3 make_logos.py --big    only the ones for 200 and 300 percent, see sdk/include/reactos/pawstrip.h

Needs Python 3 with Pillow and numpy.
"""
import struct
import sys
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(HERE.parent / 'boot'))
import make_boot as boot

PLUM, DEEP, LILAC = (74, 50, 130), (30, 17, 54), (190, 176, 228)
K = 4
F = 1       # how many times as big as at 100%


def save_clear(im, path):
    """A 32-bit picture with see-through parts, for the corner of a wizard: nothing behind the icon."""
    a = np.asarray(im.convert('RGBA')).astype(float)
    a[..., :3] *= a[..., 3:] / 255
    px = a.round().astype('uint8')[::-1, :, [2, 1, 0, 3]].tobytes()
    h, w = a.shape[:2]
    Path(path).write_bytes(struct.pack('<2sIHHI', b'BM', 54 + len(px), 0, 0, 54)
                           + struct.pack('<IiiHHIIiiII', 40, w, h, 1, 32, 0, len(px), 3780, 3780, 0, 0) + px)


def night(w, h, a=DEEP, b=PLUM):
    """Plum, brighter in the middle, like the title bars."""
    x = np.abs(np.linspace(-1, 1, w))[None, :, None]
    y = np.linspace(0, 1, h)[:, None, None]
    m = np.clip((1 - x ** 1.6) * (.35 + .65 * (1 - y)), 0, 1)
    return Image.fromarray((np.array(a) * (1 - m) + np.array(b) * m).round().astype('uint8'), 'RGB')


def badge(size):
    return boot.BADGE.resize((size, size), Image.LANCZOS)


def name(im, x, y, badge_size, text, paw_color=boot.TEAL, gap=8):
    """Badge and name side by side, drawn large and scaled down; x is the left edge, or None for centered."""
    f1, f2 = boot.font(text * K, 900), boot.font(text * K, 300)
    big = Image.new('RGBA', (im.width * K, im.height * K))
    d = ImageDraw.Draw(big)
    w = badge_size + gap + (d.textlength('Paw', f1) + d.textlength('OS', f2)) / K
    x = (im.width - w) / 2 if x is None else x
    for color, font, word, dx in ((paw_color, f1, 'Paw', 0), (boot.PINK, f2, 'OS', d.textlength('Paw', f1))):
        layer = Image.new('L', big.size)
        ImageDraw.Draw(layer).text(((x + badge_size + gap) * K + dx, (y + badge_size / 2) * K), word, 255, font, anchor='lm')
        big.paste(color + (255,), (0, 0), layer)
    small = big.resize(im.size, Image.LANCZOS)
    b = badge(badge_size)
    small.alpha_composite(b, (round(x), round(y)))
    return Image.alpha_composite(im.convert('RGBA'), small)


def line(w, h):
    x = np.linspace(0, 1, w)
    stops = [0, .3, .5, .7, 1]
    col = np.stack([np.interp(x, stops, [c[i] for c in (PLUM, boot.TEAL, (255, 255, 255), boot.PINK, PLUM)]) for i in range(3)], -1)
    return Image.fromarray(np.repeat(col[None], h, 0).round().astype('uint8'), 'RGB')


MIDDLE = (36, 22, 76)       # FANCY_MIDDLE_COLOR in msgina/shutdown.c and shell32/dialogs/dialogs.cpp
SKY = (150, 128, 240)


def round_button(kind, color, state):
    """One 33x33 round button of the shut down and log off boxes, on their middle color."""
    s, n = 16, 33       # n pixels at 100%
    c = np.array(color, float)
    ink = DEEP if sum(color) > 480 else (255, 255, 255)
    if state == 'pressed':
        c = c * .72
    elif state == 'focused':
        c = c + (255 - c) * .16
    elif state == 'off':
        c = c * .22 + np.array(MIDDLE) * .78
        ink = (128, 112, 172)
    yy, xx = np.mgrid[0:n * s, 0:n * s] / s
    far = np.hypot(xx - n / 2, yy - n / 2)
    shade = 1.12 - .30 * yy[..., None] / n
    disc = np.clip(c * shade, 0, 255)
    im = np.where((far < 14.4)[..., None], disc, np.array(MIDDLE, float))
    if state == 'focused':
        im = np.where(((far > 15) & (far < 16.3))[..., None], np.array((255, 255, 255.)), im)
    im = Image.fromarray(im.round().astype('uint8'), 'RGB')
    d = ImageDraw.Draw(im)

    def box(*xy):
        return [v * s for v in xy]

    def stroke(*points, width=2.4):
        points = [(x * s, y * s) for x, y in points]
        d.line(points, ink, round(width * s), joint='curve')
        for x, y in points:
            d.ellipse([x - width * s / 2, y - width * s / 2, x + width * s / 2, y + width * s / 2], ink)

    m = n / 2
    if kind == 'power':
        d.arc(box(m - 7.4, m - 6.8, m + 7.4, m + 8), -55, 235, ink, round(2.4 * s))
        stroke((m, m - 8), (m, m - .5))
    elif kind == 'restart':
        d.arc(box(m - 7.4, m - 7.4, m + 7.4, m + 7.4), 20, 310, ink, round(2.4 * s))
        d.polygon([(x * s, y * s) for x, y in ((m + 1.6, m - 3.2), (m + 8.4, m - 2.4), (m + 7.6, m - 9.2))], ink)
    elif kind == 'sleep':
        moon = Image.new('L', im.size)
        e = ImageDraw.Draw(moon)
        e.ellipse(box(m - 8, m - 7.6, m + 7.2, m + 7.6), 255)
        e.ellipse(box(m - 3.2, m - 10, m + 10, m + 3.2), 0)
        im.paste(ink, (0, 0), moon)
    elif kind == 'log off':
        d.arc(box(m - 8, m - 7.4, m + 6.8, m + 7.4), 52, 308, ink, round(2.4 * s))
        stroke((m - 1, m), (m + 8, m))
        stroke((m + 4.8, m - 3.2), (m + 8, m), (m + 4.8, m + 3.2))
    elif kind == 'switch user':
        for y, k in ((m - 3.4, 1), (m + 3.4, -1)):
            stroke((m - 6.6 * k, y), (m + 6.6 * k, y))
            stroke((m + 3.6 * k, y - 3), (m + 6.6 * k, y), (m + 3.6 * k, y + 3))
    return im.resize((n * F, n * F), Image.LANCZOS)


def strip(*buttons):
    im = Image.new('RGB', (33 * F, 33 * F * len(buttons)))
    for i, b in enumerate(buttons):
        im.paste(round_button(*b), (0, 33 * F * i))
    return im


def big(path):
    path = Path(path)
    return path if F == 1 else path.with_name(f'{path.stem}x{F}{path.suffix}')


def save(im, *path):
    im.convert('RGB').save(big(ROOT.joinpath(*path)))


def main():
    global F
    for F in (3,) if '--big' in sys.argv else (1, 3):
        draw()


def draw():
    # "Please wait", log on, About
    im = name(night(413 * F, 72 * F), None, 2 * F, 52 * F, 42 * F, gap=8 * F)
    ImageDraw.Draw(im).text((206 * F, 63 * F), 'Built on ReactOS. Copyright 1996-2026 ReactOS Team & Contributors', LILAC,
                            boot.font(10 * F, 700), anchor='mm')
    save(im, 'dll', 'branding', 'rosbrand', 'resources', 'bmp', 'brand_banner.bmp')
    save(line(413 * F, 5 * F), 'dll', 'branding', 'rosbrand', 'resources', 'bmp', 'brand_bannerline.bmp')

    # Live CD window and System settings: a picture and its see-through mask, on a light background
    im = np.asarray(name(Image.new('RGBA', (320 * F, 159 * F), PLUM + (0,)), None, 32 * F, 96 * F, 58 * F, gap=8 * F))
    alpha = Image.fromarray(im[..., 3])
    for res in (('base', 'system', 'userinit', 'res'), ('dll', 'cpl', 'sysdm', 'resources')):
        save(Image.fromarray(im[..., :3]), *res, 'rosbitmap.bmp')
        alpha.save(big(ROOT.joinpath(*res, 'rosbitmap_mask.bmp')))

    # Shut down and log off
    im = Image.new('RGB', (312 * F, 198 * F), MIDDLE)
    im.paste(night(312 * F, 45 * F), (0, 0))
    im.paste(night(312 * F, 44 * F), (0, 154 * F))
    im.paste(line(312 * F, 2 * F), (0, 44 * F))
    save(im, 'dll', 'win32', 'msgina', 'resources', 'dlg_bg.bmp')
    save(im, 'dll', 'win32', 'shell32', 'res', 'bitmaps', 'dlg_bg.bmp')
    im = night(312 * F, 45 * F).crop((264 * F, 2 * F, 312 * F, 42 * F)).convert('RGBA')
    im.alpha_composite(badge(34 * F), (7 * F, 3 * F))
    save(im, 'dll', 'win32', 'msgina', 'resources', 'reactos_flag.bmp')
    save(im, 'dll', 'win32', 'shell32', 'res', 'bitmaps', 'reactos_flag.bmp')
    states = ('normal', 'pressed', 'focused')
    save(strip(*[('power', boot.PINK, s) for s in states], *[('restart', boot.TEAL, s) for s in states],
               *[('sleep', SKY, s) for s in states], ('sleep', SKY, 'off')),
         'dll', 'win32', 'msgina', 'resources', 'image_strip.bmp')
    save(strip(*[('switch user', boot.TEAL, s) for s in states], *[('log off', boot.PINK, s) for s in states],
               ('switch user', boot.TEAL, 'off')),
         'dll', 'win32', 'shell32', 'res', 'bitmaps', 'image_strip.bmp')

    # Setup wizard: tall side picture and small corner picture
    y = np.linspace(0, 1, 400 * F)[:, None, None]
    im = Image.fromarray(np.repeat(np.array(PLUM) * (1 - y) + np.array(DEEP) * y, 164 * F, 1).round().astype('uint8'), 'RGB').convert('RGBA')
    im.alpha_composite(badge(112 * F), (26 * F, 26 * F))
    big_ = Image.new('RGB', (164 * K * F, 60 * K * F))
    boot.word(ImageDraw.Draw(big_), 82 * K * F, 0, 40 * K * F)
    mask = np.asarray(big_).max(-1)
    small = 164 * F, 60 * F
    im.paste(big_.resize(small, Image.LANCZOS), (0, 140 * F), Image.fromarray(mask).resize(small, Image.LANCZOS))
    im = im.convert('RGB')
    save(im if F > 1 else im.quantize(256, dither=Image.Dither.NONE).convert('RGB'), 'dll', 'win32', 'syssetup', 'resources', 'watermark.bmp')
    im = Image.new('RGBA', (49 * F, 49 * F))
    im.alpha_composite(badge(43 * F), (3 * F, 3 * F))
    save_clear(im, big(ROOT / 'dll/win32/syssetup/resources/header.bmp'))


if __name__ == '__main__':
    main()
