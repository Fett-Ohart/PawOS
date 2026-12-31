#!/usr/bin/env python3
"""Draws the PawOS name and badge for the dialogs: "Please wait", log on, shut down, About, the live CD window and Setup.

    python3 make_logos.py

Needs Python 3 with Pillow and numpy.
"""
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


def save(im, *path):
    im.convert('RGB').save(ROOT.joinpath(*path))


def main():
    # "Please wait", log on, About
    im = name(night(413, 72), None, 2, 52, 42)
    ImageDraw.Draw(im).text((206, 63), 'Built on ReactOS. Copyright 1996-2026 ReactOS Team & Contributors', LILAC,
                            boot.font(10, 700), anchor='mm')
    save(im, 'dll', 'branding', 'rosbrand', 'resources', 'bmp', 'brand_banner.bmp')
    save(line(413, 5), 'dll', 'branding', 'rosbrand', 'resources', 'bmp', 'brand_bannerline.bmp')

    # Live CD window and System settings: a picture and its see-through mask, on a light background
    im = np.asarray(name(Image.new('RGBA', (320, 159), PLUM + (0,)), None, 32, 96, 58, PLUM))
    alpha = Image.fromarray(im[..., 3])
    for res in (('base', 'system', 'userinit', 'res'), ('dll', 'cpl', 'sysdm', 'resources')):
        save(Image.fromarray(im[..., :3]), *res, 'rosbitmap.bmp')
        alpha.save(ROOT.joinpath(*res, 'rosbitmap_mask.bmp'))

    # Shut down
    im = Image.new('RGB', (312, 198), (236, 231, 246))
    im.paste(night(312, 45), (0, 0))
    im.paste(night(312, 44), (0, 154))
    im.paste(line(312, 2), (0, 44))
    save(im, 'dll', 'win32', 'msgina', 'resources', 'dlg_bg.bmp')
    im = night(312, 45).crop((264, 2, 312, 42)).convert('RGBA')
    im.alpha_composite(badge(34), (7, 3))
    save(im, 'dll', 'win32', 'msgina', 'resources', 'reactos_flag.bmp')

    # Setup wizard: tall side picture and small corner picture
    y = np.linspace(0, 1, 400)[:, None, None]
    im = Image.fromarray(np.repeat(np.array(PLUM) * (1 - y) + np.array(DEEP) * y, 164, 1).round().astype('uint8'), 'RGB').convert('RGBA')
    im.alpha_composite(badge(112), (26, 26))
    big = Image.new('RGB', (164 * K, 60 * K))
    boot.word(ImageDraw.Draw(big), 82 * K, 0, 40 * K)
    mask = np.asarray(big).max(-1)
    im.paste(big.resize((164, 60), Image.LANCZOS), (0, 140), Image.fromarray(mask).resize((164, 60), Image.LANCZOS))
    save(im.convert('RGB').quantize(256, dither=Image.Dither.NONE).convert('RGB'), 'dll', 'win32', 'syssetup', 'resources', 'watermark.bmp')
    im = Image.new('RGBA', (49, 49), (255, 255, 255, 255))
    im.alpha_composite(badge(45), (2, 2))
    save(im, 'dll', 'win32', 'syssetup', 'resources', 'header.bmp')


if __name__ == '__main__':
    main()
