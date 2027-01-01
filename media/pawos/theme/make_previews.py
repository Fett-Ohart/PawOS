#!/usr/bin/env python3
"""Draws the small picture of each look that the Themes page (dll/cpl/desk/themes.c) shows, and the smaller
one for Setup (dll/win32/syssetup).

    python3 make_previews.py

A part of the wallpaper, a window, the taskbar with its Start button. Needs Python 3 with Pillow and numpy.
"""
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw, ImageFilter
from make_theme import LOOKS, THEMES
import glass

W, H, K = 480, 300, 3
SETUP = THEMES.parents[1] / 'dll/win32/syssetup/resources'
WALLS = Path(__file__).resolve().parents[1] / 'wallpaper'


def rgb(c):
    return tuple(int(c[i:i + 2], 16) for i in (1, 3, 5))


def fade(colors, w, h):
    """The colors from top to bottom"""
    at = np.linspace(0, len(colors) - 1, h)
    c = np.array([rgb(x) for x in colors], float)
    row = np.stack([np.interp(at, range(len(colors)), c[:, i]) for i in range(3)], 1)
    return Image.fromarray(np.repeat(row[:, None], w, 1).round().astype('uint8'), 'RGB')


def shape(w, h, r, corners=(True,) * 4):
    m = Image.new('L', (w, h))
    ImageDraw.Draw(m).rounded_rectangle((0, 0, w - 1, h - 1), r, fill=255, corners=corners)
    return m


def preview(look):
    v = {**(glass.DEFAULTS if look.get('style') == 'glass' else {}), **look}
    v = {k: c for k, c in v.items() if c is not None}
    w, h = W * K, H * K
    name = v.get('wallpaper', 'Midnight Rune')
    wall = next(p for p in (WALLS / f'{name}.jpg', WALLS / f'{name}.bmp') if p.exists())
    im = Image.open(wall).convert('RGB')
    s = max(w / im.width, h / im.height)
    im = im.resize((round(im.width * s) + 1, round(im.height * s) + 1), Image.LANCZOS)
    x = (im.width - w) // 2
    im = im.crop((x, 0, x + w, h))

    # real glass shows the blurred wallpaper
    fog = im.filter(ImageFilter.GaussianBlur(9 * K))
    on_, _, _, bar_ = v.get('clear') or (1,) * 4
    bw, bh, bx, by, r, cap = 240 * K, 150 * K, 66 * K, 62 * K, 10 * K, 26 * K
    shadow = Image.new('L', im.size)
    shadow.paste(shape(bw, bh, r), (bx, by + 5 * K))
    shadow = shadow.filter(ImageFilter.GaussianBlur(9 * K)).point(lambda a: a * 6 // 10)
    im.paste(Image.new('RGB', im.size), (0, 0), shadow)

    dark = sum(rgb(v['face'])) < 384
    edge = v.get('rim', v['edge'])
    im.paste(rgb(edge), (bx - K, by - K), shape(bw + 2 * K, bh + 2 * K, r + K))
    win = Image.new('RGB', (bw, bh), rgb(v['face']))
    win.paste(Image.blend(fog.crop((bx, by, bx + bw, by + cap)), fade(v['caption'], bw, cap), on_), (0, 0))
    d = ImageDraw.Draw(win)
    title = v.get('title_text', '#ffffff')
    d.rounded_rectangle((12 * K, 10 * K, 72 * K, 16 * K), 3 * K, fill=rgb(title))
    close = v.get('close', v.get('go', v.get('start')))
    win.paste(fade(close, 22 * K, 14 * K), (bw - 29 * K, 6 * K), shape(22 * K, 14 * K, 4 * K))
    ink, page = rgb(v.get('text', '#241542')), rgb(v.get('page', '#ffffff' if not dark else v['face']))
    for i, wide in enumerate((120, 168, 142)):
        y = (44 + i * 15) * K
        c = tuple((a * 9 + b * 7) // 16 for a, b in zip(ink, rgb(v['face'])))
        d.rounded_rectangle((16 * K, y, (16 + wide) * K, y + 5 * K), 2 * K, fill=c)
    do = v.get('do', [v.get('bean', '#4fe3cf'), v.get('accent', '#1f9c98')])
    win.paste(fade(do, 62 * K, 20 * K), (bw - 78 * K, bh - 32 * K), shape(62 * K, 20 * K, 5 * K))
    im.paste(win, (bx, by), shape(bw, bh, r))

    tb = 24 * K
    im.paste(Image.blend(fog.crop((0, h - tb, w, h)), fade(v['bar'], w, tb), bar_), (0, h - tb))
    im.paste(fade(v.get('go', v.get('start')), 56 * K, 18 * K), (4 * K, h - tb + 3 * K), shape(56 * K, 18 * K, 9 * K))
    return im.resize((W, H), Image.LANCZOS)


def main():
    for look in LOOKS.values():
        im = preview(look)
        im.save(THEMES / look['folder'] / 'preview.jpg', quality=90, subsampling=0)
        small = SETUP / f"thm{look['folder'].lower()}.bmp"
        if small.exists():  # Setup shows nine looks, Sea Glass waits on the Themes page
            im.resize((110, 69), Image.LANCZOS).save(small)
            im.resize((220, 138), Image.LANCZOS).save(small.with_name(small.stem + 'x2.bmp'))


if __name__ == '__main__':
    main()
