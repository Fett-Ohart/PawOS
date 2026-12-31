#!/usr/bin/env python3
"""Puts the Paper Moon pictures on the system's icons, following icons.txt.

    python3 make_icons.py            draws everything, writes the .ico files, art/ and touches the .rc files
    python3 make_icons.py --only X   the same for the icons whose folder or picture has X in its name
    python3 make_icons.py --moving   draws the moving pictures into moving/: all frames side by side, see README.md there
    python3 make_icons.py --sheet F  only draws an overview picture into F
    python3 make_icons.py --set clockwork ClockworkCabin
                                     packs the pictures in clockwork/ as the icons of the look Clockwork Cabin (see README.md)

After a change to the Paper Moon icons the last one has to run again, because it finds each icon by its old picture.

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


def parts_of(b):
    """The pictures in the bytes of an .ico file: [(size, data)]."""
    for i in range(struct.unpack_from('<H', b, 4)[0]):
        w, *_, size, at = struct.unpack_from('<BBBBHHII', b, 6 + 16 * i)
        yield w or 256, b[at:at + size]


def seen(data, size):
    """The pixels as they show: where a picture is see-through its colors count less."""
    b = Image.open(io.BytesIO(data)).convert('RGBA').tobytes() if data[:4] == b'\x89PNG' else data[40:40 + size * size * 4]
    a = np.frombuffer(b, np.uint8).reshape(size, size, 4).astype(float)
    a[..., :3] *= a[..., 3:] / 255
    return a


def same(old, new):
    """Is this the same icon, but for the tiny differences a browser makes from one run to the next?"""
    a, b = dict(parts_of(old)), list(parts_of(new))
    if set(a) != {z for z, _ in b}:
        return False
    for z, y in b:
        x = a[z]
        if x == y:
            continue
        if x[:4] != y[:4]:
            return False
        x, y = (seen(p, z) for p in (x, y))
        if np.abs(x - y).mean() > 1:
            return False
    return True


def fnv(data):
    """The checksum PawIcons_Find in user32 works out."""
    h = 0xcbf29ce484222325
    for c in data:
        h = (h ^ c) * 0x100000001b3 & 0xffffffffffffffff
    return h


class Set:
    """A folder with one big picture for each name, instead of drawings that know every size."""

    def __init__(self, folder):
        self.folder = folder
        self.whole = lru_cache(None)(self.whole)

    def whole(self, name):
        """The picture without the empty space around it, or None."""
        f = self.folder / f'{name}.png'
        if not f.exists():
            return None
        im = Image.open(f).convert('RGBA')
        if name.endswith('mark'):  # lies on top of another icon, in the corner at the bottom left
            top, im = im.crop(im.getbbox()), Image.new('RGBA', (256, 256))
            im.paste(shrink(top, 106, 106), (3, 148))
            return im
        x0, y0, x1, y1 = im.getchannel('A').point(lambda a: 255 * (a > 24)).getbbox()
        r = max(x1 - x0, y1 - y0, im.width * .6) / 2 + 1
        x, y = (x0 + x1) / 2, (y0 + y1) / 2
        return im.crop((round(x - r), round(y - r), round(x + r), round(y + r)))

    def draw(self, spec, size):
        base, _, badge = spec.partition('+')
        a, b = self.whole(base), badge and self.whole(badge)
        if a is None or b is None:
            return None
        im = shrink(a, size, size)
        if badge:
            n = round(size * (.54 if size > 24 else .62))
            top = shrink(b, n, n)
            # a dark edge keeps the small picture apart from the big one
            edge = Image.new('RGBA', im.size)
            edge.paste((24, 12, 6, 255), (size - n, size - n), top.getchannel('A').filter(ImageFilter.MaxFilter(3)))
            im.alpha_composite(edge)
            im.alpha_composite(top, (size - n, size - n))
        if size <= 48:
            rgb = im.convert('RGB').filter(ImageFilter.UnsharpMask(.8, 70 if size > 24 else 110, 0))
            rgb.putalpha(im.getchannel('A'))
            im = rgb
        return im


def pack(name, look):
    """Writes the icons of a look into media/themes/LOOK/icons.pak. Format: win32ss/user/user32/misc/pawicons.c."""
    pictures, found, left = Set(HERE / name), {}, set()
    for spec, f in table():
        spec = spec.partition('@')[0]
        for size, data in parts_of(f.read_bytes()):
            im = pictures.draw(spec, size)
            if im is None:
                left.add(spec)
                continue
            png = io.BytesIO()
            im.save(png, 'PNG', optimize=True)
            found[fnv(data)] = png.getvalue()
    head, body, at = b'PAWICONS' + struct.pack('<II', len(found), 0), b'', 16 + 16 * len(found)
    where = {}  # the same picture is stored once
    for h in sorted(found):
        png = found[h]
        if png not in where:
            where[png] = at + len(body)
            body += png
        head += struct.pack('<QII', h, where[png], len(png))
    out = ROOT / 'media/themes' / look / 'icons.pak'
    out.write_bytes(head + body)
    print(len(found), 'pictures,', out.stat().st_size // 1024, 'KB. Stay as they are:', *sorted(left))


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
    if '--set' in sys.argv:
        pack(*sys.argv[-2:])
        return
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
        moves = 'glint', 'glintdog', 'dogsits'
        pics = draw_all({(f'{w}~{n}', z) for w in moves for n in range(paper.FRAMES) for z in MOVING})
        for w in moves:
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
    folders, new = set(), 0
    for spec, f in jobs:
        data = ico(spec, pics)
        if same(f.read_bytes(), data):
            continue
        f.write_bytes(data)
        new += 1
        folders.add(f.parent)
    # the build doesn't notice a changed .ico, only a changed .rc
    for d in folders:
        while d != ROOT:
            for rc in d.glob('*.rc'):
                rc.touch()
            if (d / 'CMakeLists.txt').exists():
                break
            d = d.parent
    print(len(jobs), 'icons,', new, 'of them new')


if __name__ == '__main__':
    main()
