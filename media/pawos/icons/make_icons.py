#!/usr/bin/env python3
"""Puts the pictures from art/ on the system's icons, following icons.txt.

    python3 make_icons.py            writes the .ico files and touches the .rc files that use them
    python3 make_icons.py --sheet F  only draws an overview picture into F

Needs Python 3 with Pillow and numpy. New pictures come from render.py.
"""
import io, re, struct, sys
from functools import lru_cache
from pathlib import Path
import numpy as np
from PIL import Image, ImageFilter

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
SIZES = (48, 32, 24, 16, 20, 40, 64, 96)  # the first four for 100 and 150 %, the rest for 125, 200 and 300 %
PACKED = (40, 64, 96)  # stored as PNG, or the disc would grow by 30 MB
BIG = 256


def shrink(im, w, h):
    """Smaller, with the see-through part weighed in so that edges don't go dark."""
    return im.convert('RGBa').resize((w, h), Image.LANCZOS).convert('RGBA')


@lru_cache(None)
def art(name):
    im = Image.open(HERE / 'art' / f'{name}.png').convert('RGBA')
    im = im.crop(im.getchannel('A').point(lambda a: 255 * (a > 8)).getbbox())
    f = (BIG - 8) / max(im.size)
    im = shrink(im, round(im.width * f), round(im.height * f))
    out = Image.new('RGBA', (BIG, BIG))
    out.alpha_composite(im, ((BIG - im.width) // 2, (BIG - im.height) // 2))
    return out


def draw(spec, size):
    base, _, badge = spec.partition('+')
    k = 4 if size > 16 else 8
    im = art(base).copy()
    if badge:
        w = int(BIG * (.56 if size > 16 else .62))
        b = shrink(art(badge), w, w)
        pos = (BIG - w, BIG - w)
        # a dark rim keeps the badge apart from the picture under it
        a = Image.new('L', im.size)
        a.paste(b.getchannel('A'), pos)
        rim = a.filter(ImageFilter.MaxFilter(2 * (BIG // size) // 2 * 2 + 1)).filter(ImageFilter.GaussianBlur(2))
        im = Image.composite(Image.composite(Image.new('RGBA', im.size, (26, 15, 58, 255)), im, im.getchannel('A')), im, rim)
        im.alpha_composite(b, pos)
    im = shrink(im, size, size)
    if size <= 24:
        rgb = im.convert('RGB').filter(ImageFilter.UnsharpMask(1, 60, 0))
        rgb.putalpha(im.getchannel('A'))
        im = rgb
    return im


@lru_cache(None)
def ico(spec):
    spec, _, only = spec.partition('@')
    sizes = (int(only),) if only else SIZES
    parts = []
    for s in sizes:
        if s in PACKED:
            png = io.BytesIO()
            draw(spec, s).save(png, 'PNG', optimize=True)
            parts.append(png.getvalue())
            continue
        a = np.asarray(draw(spec, s))[::-1]
        mask = np.packbits(a[..., 3] < 128, axis=1)
        mask = np.pad(mask, ((0, 0), (0, -mask.shape[1] % 4)))
        head = struct.pack('<IiiHHIIiiII', 40, s, s * 2, 1, 32, 0, s * s * 4 + mask.size, 0, 0, 0, 0)
        parts.append(head + a[..., [2, 1, 0, 3]].tobytes() + mask.tobytes())
    out, at = struct.pack('<HHH', 0, 1, len(sizes)), 6 + 16 * len(sizes)
    for s, p in zip(sizes, parts):
        out += struct.pack('<BBBBHHII', s, s, 0, 0, 1, 32, len(p), at)
        at += len(p)
    return out + b''.join(parts)


def table():
    folder = None
    for line in (HERE / 'icons.txt').read_text().splitlines():
        line = line.split('#')[0].strip()
        if line.startswith('['):
            folder = ROOT / line[1:-1]
        elif line:
            spec, names = line.split(':')
            for n in names.split():
                f = folder / f'{n}.ico'
                if not f.exists():
                    sys.exit(f'No such icon: {f}')
                yield spec, f


def main():
    jobs = list(table())
    if '--sheet' in sys.argv:
        specs = sorted({s for s, _ in jobs if '@' not in s})
        sheet = Image.new('RGB', (16 * 100, (len(specs) + 15) // 16 * 56), (236, 232, 245))
        for i, s in enumerate(specs):
            x, y = i % 16 * 100 + 4, i // 16 * 56 + 4
            for size, dx in ((48, 0), (24, 50), (16, 76)):
                im = draw(s, size)
                sheet.paste(im, (x + dx, y), im)
        sheet.save(sys.argv[-1])
        return
    folders = set()
    for spec, f in jobs:
        f.write_bytes(ico(spec))
        folders.add(f.parent)
    # the build doesn't notice a changed .ico, only a changed .rc
    for d in folders:
        while d != ROOT:
            for rc in d.glob('*.rc'):
                rc.touch()
            if (d / 'CMakeLists.txt').exists():
                break
            d = d.parent
    print(len(jobs), 'icons')


if __name__ == '__main__':
    main()
