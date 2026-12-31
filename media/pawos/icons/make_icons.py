#!/usr/bin/env python3
"""Puts the Paper Moon pictures on the system's icons, following icons.txt.

    python3 make_icons.py            draws everything, writes the .ico files, art/ and touches the .rc files
    python3 make_icons.py --only X   the same for the icons whose folder or picture has X in its name
    python3 make_icons.py --moving   draws the moving pictures into moving/: all frames side by side, see README.md there
    python3 make_icons.py --sheet F  only draws an overview picture into F

The pictures are drawn in paper.py. Every size is drawn from the original, never shrunk from a bigger one.
Needs Python 3 with Pillow and numpy, and Node with Playwright (its Chromium turns the drawings into pixels).
Building PawOS needs none of that: the finished icons are in the repository.
"""
import io, json, re, struct, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor
from functools import lru_cache
from pathlib import Path
import numpy as np
from PIL import Image, ImageFilter

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(HERE))
import paper

SIZES = (48, 32, 24, 16, 20, 40, 64, 96)  # the first four for 100 and 150 %, the rest for 125, 200 and 300 %
PACKED = (40, 64, 96)  # stored as PNG, or the disc would grow by 30 MB
BIG = 256
MOVING = (32, 48, 64, 96, 128, 192)
SHOT = """const {chromium}=require('playwright');(async()=>{const b=await chromium.launch(),p=await b.newPage({viewport:{width:%d,height:%d}});
await p.goto('file://%s');await p.screenshot({path:'%s',omitBackground:true});await b.close()})().catch(e=>{console.error(e);process.exit(1)})"""


def shrink(im, w, h):
    """Smaller, with the see-through part weighed in so that edges don't go dark."""
    return im.convert('RGBa').resize((w, h), Image.LANCZOS).convert('RGBA')


@lru_cache(None)
def art(name):
    """A finished picture of 256 pixels, for other scripts too."""
    return Image.open(HERE / 'art' / f'{name}.png').convert('RGBA')


def page(jobs):
    """[(spec, size)], all of one size, as a web page."""
    size, cols = jobs[0][1], 16
    ids = lambda s, i: re.sub(r'(id="|url\(#)(\w+)(?=["\)])', lambda m: f'{m[1]}{m[2]}_{i}', s)
    html = '<!doctype html><body style="margin:0">' + ''.join(
        f'<div style="position:absolute;left:{i % cols * size}px;top:{i // cols * size}px;width:{size}px;height:{size}px;overflow:hidden">{ids(paper.svg(*j), i)}</div>'
        for i, j in enumerate(jobs))
    return jobs, size, cols, html


def shoot(a):
    """Turns such a page into {(spec, size): picture}."""
    jobs, size, cols, html = a
    with tempfile.TemporaryDirectory() as d:
        (Path(d) / 'a.html').write_text(html)
        subprocess.run(['node', '-e', SHOT % (cols * size, (len(jobs) + cols - 1) // cols * size, f'{d}/a.html', f'{d}/a.png')], check=True)
        im = Image.open(f'{d}/a.png').convert('RGBA')
        im.load()
    return {j: im.crop((i % cols * size, i // cols * size, (i % cols + 1) * size, (i // cols + 1) * size)) for i, j in enumerate(jobs)}


def draw_all(jobs):
    """Draws a set of (spec, size), a few browsers at a time."""
    parts = []
    for size in sorted({s for _, s in jobs}, reverse=True):
        a = sorted(j for j in jobs if j[1] == size)
        n = 64 if size > 64 else 128
        parts += [a[i:i + n] for i in range(0, len(a), n)]
    out = {}
    with ThreadPoolExecutor(3) as pool:
        for r in pool.map(shoot, [page(a) for a in parts]):  # paper.py itself isn't made for threads
            out.update(r)
    return out


def sizes(spec):
    spec, _, only = spec.partition('@')
    return spec, (int(only),) if only else SIZES


def ico(spec, pics):
    spec, wanted = sizes(spec)
    parts = []
    for s in wanted:
        im = pics[spec, s]
        if s in PACKED:
            png = io.BytesIO()
            im.save(png, 'PNG', optimize=True)
            parts.append(png.getvalue())
            continue
        a = np.asarray(im)[::-1]
        mask = np.packbits(a[..., 3] < 128, axis=1)
        mask = np.pad(mask, ((0, 0), (0, -mask.shape[1] % 4)))
        head = struct.pack('<IiiHHIIiiII', 40, s, s * 2, 1, 32, 0, s * s * 4 + mask.size, 0, 0, 0, 0)
        parts.append(head + a[..., [2, 1, 0, 3]].tobytes() + mask.tobytes())
    out, at = struct.pack('<HHH', 0, 1, len(wanted)), 6 + 16 * len(wanted)
    for s, p in zip(wanted, parts):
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
                if f.exists():
                    yield spec, f
                else:
                    print('Not here (yet):', f.relative_to(ROOT))


def main():
    jobs = list(table())
    if '--sheet' in sys.argv:
        specs = sorted({s.partition('@')[0] for s, _ in jobs})
        pics = draw_all({(s, z) for s in specs for z in (48, 24, 16)})
        sheet_ = Image.new('RGB', (16 * 100, (len(specs) + 15) // 16 * 56), (236, 232, 245))
        for i, s in enumerate(specs):
            x, y = i % 16 * 100 + 4, i // 16 * 56 + 4
            for size, dx in ((48, 0), (24, 50), (16, 76)):
                sheet_.paste(pics[s, size], (x + dx, y), pics[s, size])
        sheet_.save(sys.argv[-1])
        return
    if '--moving' in sys.argv:
        (HERE / 'moving').mkdir(exist_ok=True)
        pics = draw_all({(f'{w}~{n}', z) for w in ('glint', 'dogsits') for n in range(paper.FRAMES) for z in MOVING})
        for w in ('glint', 'dogsits'):
            for z in MOVING:
                im = Image.new('RGBA', (z * paper.FRAMES, z))
                for n in range(paper.FRAMES):
                    im.paste(pics[f'{w}~{n}', z], (n * z, 0))
                im.save(HERE / 'moving' / f'{w}-{z}.png', optimize=True)
        return
    if '--only' in sys.argv:
        x = sys.argv[-1]
        jobs = [(s, f) for s, f in jobs if x in s or x in str(f.relative_to(ROOT))]
    todo = {(sizes(s)[0], z) for s, _ in jobs for z in sizes(s)[1]}
    if '--only' not in sys.argv:
        todo |= {(n, BIG) for n in paper.NAMES}
    pics = draw_all(todo)
    for (s, z), im in pics.items():
        if z == BIG:
            im.save(HERE / 'art' / f'{s}.png', optimize=True)
    folders = set()
    for spec, f in jobs:
        f.write_bytes(ico(spec, pics))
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
