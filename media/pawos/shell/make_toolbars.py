#!/usr/bin/env python3
"""Draws the small pictures on toolbar buttons: folder windows, web pages and the ones every program can borrow.

    python3 make_toolbars.py            writes the .bmp files and touches the .rc files that use them
    python3 make_toolbars.py --big      only writes the ones for 200 and 300 percent
    python3 make_toolbars.py --sheet F  only draws an overview picture into F

Needs Python 3 with Pillow and numpy. The colors are middle tones, so they read on light and dark bars.
"""
import math, struct, sys
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(HERE.parent / 'icons'))
import make_icons as icons

K = 16  # drawing units per pixel of a 16 pixel picture
TEAL, PINK, LILAC, PAPER, INK, GOLD = '#14b8ae', '#ff4f9e', '#a58be6', '#fff3dc', '#5a4594', '#ffc857'  # as in icons/paper.py


class Pen:
    """Draws on a 16 x 16 grid, much bigger than needed."""
    def __init__(self):
        self.im = Image.new('RGBA', (16 * K, 16 * K))
        self.d = ImageDraw.Draw(self.im)

    def line(self, *p, c=TEAL, t=2.0):
        q = [(x * K, y * K) for x, y in p]
        self.d.line(q, c, round(t * K), joint='curve')
        r = t * K / 2
        for x, y in q:
            self.d.ellipse((x - r, y - r, x + r, y + r), c)
        return self

    def shape(self, *p, c=TEAL, r=.7):
        q = [(x * K, y * K) for x, y in p]
        self.d.polygon(q, c)
        return self.line(*p, p[0], c=c, t=2 * r)

    def box(self, x, y, x2, y2, c=PAPER, r=1.2, edge=None, t=1.0):
        self.d.rounded_rectangle((x * K, y * K, x2 * K, y2 * K), r * K, c, edge, round(t * K) if edge else 1)
        return self

    def dot(self, x, y, r, c=TEAL):
        self.d.ellipse(((x - r) * K, (y - r) * K, (x + r) * K, (y + r) * K), c)
        return self

    def arc(self, x, y, r, a, b, c=TEAL, t=2.0):
        n = 40
        return self.line(*[(x + r * math.cos(math.radians(a + (b - a) * i / n)), y + r * math.sin(math.radians(a + (b - a) * i / n)))
                           for i in range(n + 1)], c=c, t=t)

    def put(self, name, x, y, s):
        self.im.alpha_composite(icons.shrink(icons.art(name), round(s * K), round(s * K)), (round(x * K), round(y * K)))
        return self


def arrow(p, x, y, way, s=1.0, c=TEAL):
    """A plump arrow around x, y."""
    pts = [(-5.4, 0), (-.6, -4.8), (-.6, -1.9), (5, -1.9), (5, 1.9), (-.6, 1.9), (-.6, 4.8)]
    turn = {'left': lambda a, b: (a, b), 'right': lambda a, b: (-a, b), 'up': lambda a, b: (b, a), 'down': lambda a, b: (b, -a)}[way]
    return p.shape(*[(x + turn(a, b)[0] * s, y + turn(a, b)[1] * s) for a, b in pts], c=c)


def page(p, x=3, y=1.2, w=10, h=13.6, lines=True):
    p.box(x, y, x + w, y + h, PAPER, 1.4, INK, .9)
    if lines:
        for i in range(3):
            p.line((x + 2.6, y + h * (.3 + .2 * i)), (x + w - (2.6 if i < 2 else 4.6), y + h * (.3 + .2 * i)), c=LILAC, t=1)
    return p


def bend(p, back, c=TEAL):
    """Undo, and redo as its mirror picture."""
    m = (lambda x: x) if back else (lambda x: 16 - x)
    p.line((m(4), 5.6), (m(9.2), 5.6), c=c, t=2.2)
    a = [(m(9.2 + 3.9 * math.sin(math.radians(i))), 9.5 - 3.9 * math.cos(math.radians(i))) for i in range(0, 181, 6)]
    p.line(*a, (m(6), 13.4), c=c, t=2.2)
    return p.shape((m(1.8), 5.6), (m(6), 2), (m(6), 9.2), c=c, r=.5)


def pic_window(p, x=1.2, y=2.4, w=13.6, h=11.2):
    p.box(x, y, x + w, y + h, PAPER, 1.6, INK, .9)
    p.box(x, y, x + w, y + 3, INK, 1.4)
    return p.box(x, y + 1.6, x + w, y + 3, INK, 0)


def tiles(p, n):
    p.box(.8, .8, 15.2, 15.2, PAPER, 2, INK, .9)
    cols = (TEAL, PINK, LILAC, GOLD)
    if n == 'large':
        for i, c in enumerate(cols):
            p.box(3 + i % 2 * 5.5, 3 + i // 2 * 5.5, 7.4 + i % 2 * 5.5, 7.4 + i // 2 * 5.5, c, 1.1)
    elif n == 'small':
        for i in range(9):
            x, y = 2.9 + i % 3 * 3.7, 2.9 + i // 3 * 3.7
            p.box(x, y, x + 2.7, y + 2.7, cols[(i * 3 + i // 3) % 4], .8)
    else:
        for i in range(3):
            y = 4.3 + i * 3.7
            p.dot(4.1, y, 1.15, cols[i])
            p.line((7, y), (12.4, y), c=INK, t=1.1)
            if n == 'details':
                p.line((10, y), (10, y), c=PAPER, t=1.2)
    return p


def lens(p):
    p.line((10.4, 10.4), (13.8, 13.8), c=INK, t=2.9)
    p.dot(6.6, 6.6, 5.6, LILAC).dot(6.6, 6.6, 3.9, '#d5fbf6')
    return p.arc(6.6, 6.6, 2.4, 190, 260, c='#ffffff', t=1)


def cut(p):
    p.line((4.2, 1.8), (10.2, 11), c=LILAC, t=2).line((11.8, 1.8), (5.8, 11), c=LILAC, t=2)
    for x in (4.4, 11.6):
        p.dot(x, 12.2, 2.9, PINK)
        p.d.ellipse(((x - 1.3) * K, 10.9 * K, (x + 1.3) * K, 13.5 * K), (0, 0, 0, 0))
    return p


def paste(p):
    p.box(1.8, 1.8, 12, 14.6, LILAC, 1.6, INK, .8).box(4.6, .7, 9.2, 3.4, GOLD, .9)
    return page(p, 6, 5.2, 8.6, 10)


def cross(p, x=8, y=8, s=4, c=PINK, t=2.6):
    return p.line((x - s, y - s), (x + s, y + s), c=c, t=t).line((x + s, y - s), (x - s, y + s), c=c, t=t)


def sort(p, what):
    arrow(p, 12.2, 8.4, 'down', .8)
    c = {'name': TEAL, 'size': PINK, 'date': LILAC, 'type': GOLD}[what]
    for i in range(3):
        w = {'name': 5, 'size': 2.2 + 1.6 * i, 'date': 5.4 - 1.5 * i, 'type': 3.4}[what]
        p.line((1.8, 3.4 + i * 4.6), (1.8 + w - .6, 3.4 + i * 4.6), c=c, t=2.1)
    return p


def spin(p):
    """Refresh: one big loop with one arrow head."""
    p.arc(8, 8.4, 5.2, -20, 265, t=2.3)
    return p.shape((8.2, .9), (8.2, 6.3), (12.4, 3.4), r=.4)


def house(p):
    p.box(3.4, 7, 12.6, 14.4, PAPER, 1, INK, .8).shape((8, 1.9), (1.7, 7.7), (14.3, 7.7), c=PINK, r=.8)
    return p.box(6.4, 9.6, 9.6, 14.2, TEAL, .6)


def letter(p, s, c=TEAL):
    f = icons_font(13)
    p.d.text((8 * K, 8 * K), s, c, f, anchor='mm')
    return p


def icons_font(size):
    sys.path.insert(0, str(HERE.parent / 'boot'))
    import make_boot
    return make_boot.font(size * K, 900)


def corners(p):
    for x, y in ((0, 0), (1, 0), (0, 1), (1, 1)):
        a, b = (2 if not x else 14), (2 if not y else 14)
        sx, sy = (1 if not x else -1), (1 if not y else -1)
        p.line((a, b + 3.4 * sy), (a, b), (a + 3.4 * sx, b), t=2).line((a, b), (a + 3.6 * sx, b + 3.6 * sy), t=1.6)
    return p


def close(p):
    p.box(.8, .8, 15.2, 15.2, PINK, 5)
    return cross(p, s=2.9, c='#ffffff', t=2.3)


def book(p):
    return p.shape((3.6, 1.8), (12.4, 1.8), (12.4, 14), (8, 10.4), (3.6, 14), c=PINK, r=.7)


def plus(p, x=12, y=4, c=GOLD):
    return p.line((x - 2.4, y), (x + 2.4, y), c=c, t=1.7).line((x, y - 2.4), (x, y + 2.4), c=c, t=1.7)


def two_pages(p):
    page(p, 1.2, .9, 9, 11, False)
    return page(p, 5.6, 4.3, 9, 11)


def windows(p):
    pic_window(p, 1, 1.4, 10, 8.4)
    return pic_window(p, 5, 6.2, 10, 8.4)


art = lambda name: lambda p: p.put(name, 0, 0, 16)
D = {
    'back': lambda p: arrow(p, 8, 8, 'left', 1.18), 'next': lambda p: arrow(p, 8, 8, 'right', 1.18),
    'up': lambda p: arrow(p.put('folder', 0, 1, 15), 11, 5.6, 'up', .78, c=TEAL),
    'favorite': art('heart'), 'favorite+': lambda p: plus(p.put('heart', 0, 1.5, 14)), 'tree': pic_window,
    'cut': cut, 'copy': two_pages, 'paste': paste, 'undo': lambda p: bend(p, True), 'redo': lambda p: bend(p, False),
    'delete': lambda p: cross(p, s=4.6, t=3), 'new': lambda p: plus(page(p)), 'open': art('open'), 'save': art('floppy'),
    'preview': lambda p: page(p, 1.6, 1).put('find', 6, 6, 10), 'settings': lambda p: page(p, 1.6, 1).put('gear', 6, 6, 10),
    'help': art('help'), 'find': lens, 'replace': lambda p: arrow(lens(p), 11.6, 4, 'right', .6, c=PINK), 'print': art('printer'),
    'large': lambda p: tiles(p, 'large'), 'small': lambda p: tiles(p, 'small'), 'list': lambda p: tiles(p, 'list'),
    'details': lambda p: tiles(p, 'details'),
    'by name': lambda p: sort(p, 'name'), 'by size': lambda p: sort(p, 'size'), 'by date': lambda p: sort(p, 'date'), 'by type': lambda p: sort(p, 'type'),
    'connect': lambda p: plus(p.put('drive', 0, 2, 14)), 'disconnect': lambda p: cross(p.put('drive', 0, 1, 14), 11.8, 11.6, 2.2, t=2),
    'folder+': lambda p: plus(p.put('folder', 0, 1.5, 14.5)), 'folder': art('folder'),
    'send': lambda p: arrow(page(p, 1, 1.2, 9), 10.4, 8, 'right', .82), 'take': lambda p: arrow(page(p, 5.6, 1.2, 9), 5.6, 8, 'left', .82),
    'phone': art('phone'), 'rename': lambda p: letter(p, 'A'), 'archive': art('backup'), 'windows': windows,
    'stop': close, 'refresh': spin, 'home': house, 'gear': art('gear'), 'music': art('music'), 'history': art('clock'),
    'mail': art('mail'), 'full': corners, 'page': page, 'language': art('font'), 'web': art('web'),
    'loose': lambda p: pin(p, False), 'cross': lambda p: cross(p, c=LILAC, t=2), 'stuck': lambda p: pin(p, True),
}
STD = 'cut copy paste undo redo delete new open save preview settings help find replace print'.split()
VIEW = 'large,small,list,details,by name,by size,by date,by type,up,connect,disconnect,folder+,small'.split(',')
HIST = 'back,next,favorite,favorite+,tree'.split(',')
WINDOW = HIST + STD + VIEW + 'send,take,phone,phone,large,small,rename,details,undo,redo,archive,send,take,windows'.split(',')
WEB = 'back next stop refresh home find favorite print language page gear music history mail full folder'.split()
EDIT = 'cut copy paste language web preview'.split()
STRIPS = [('dll/win32/browseui/res/214.bmp', WINDOW, 24, 0), ('dll/win32/browseui/res/215.bmp', WINDOW, 24, 1),
          ('dll/win32/browseui/res/216.bmp', WINDOW, 16, 0), ('dll/win32/browseui/res/217.bmp', WINDOW, 16, 1),
          ('dll/win32/browseui/res/230.bmp', ['next'], 20, 0), ('dll/win32/browseui/res/231.bmp', ['next'], 20, 1),
          ('dll/win32/shell32/res/bitmaps/204.bmp', WEB, 24, 0), ('dll/win32/shell32/res/bitmaps/205.bmp', WEB, 24, 1),
          ('dll/win32/shell32/res/bitmaps/206.bmp', WEB, 16, 0), ('dll/win32/shell32/res/bitmaps/207.bmp', WEB, 16, 1),
          ('dll/win32/shell32/res/bitmaps/225.bmp', EDIT, 16, 0), ('dll/win32/shell32/res/bitmaps/226.bmp', EDIT, 16, 1),
          ('dll/win32/shell32/res/bitmaps/227.bmp', EDIT, 24, 0), ('dll/win32/shell32/res/bitmaps/228.bmp', EDIT, 24, 1)]
for n, names in (('hist', HIST), ('std', STD), ('view', VIEW[:12])):
    STRIPS += [(f'dll/win32/comctl32/idb_{n}_large.bmp', names, 24, 0), (f'dll/win32/comctl32/idb_{n}_small.bmp', names, 16, 0)]


def draw(name, size, hot=0):
    p = Pen()
    D[name](p)
    im = icons.shrink(p.im, size, size)
    if hot:  # a little brighter with the pointer on it
        a = np.asarray(im).astype(float)
        a[..., :3] += (255 - a[..., :3]) * .18
        im = Image.fromarray(a.round().astype('uint8'), 'RGBA')
    return im


def save32(path, im):
    a = np.asarray(im)[::-1, :, [2, 1, 0, 3]].copy()
    a[a[..., 3] == 0] = 0
    h, w = a.shape[:2]
    path.write_bytes(struct.pack('<2sIHHI', b'BM', 54 + a.nbytes, 0, 0, 54) +
                     struct.pack('<IiiHHIIiiII', 40, w, h, 1, 32, 0, a.nbytes, 2835, 2835, 0, 0) + a.tobytes())


def pin(p, stuck):
    """The pin on side panels: lying down while loose, standing up while it holds."""
    p.line((3, 8) if not stuck else (4, 12.4), (7, 8) if not stuck else (7, 9), c=LILAC, t=1.6)
    if stuck:
        return p.line((5, 6.6), (9.6, 11.2), c=TEAL, t=2.4).line((8.4, 8), (11.4, 4.6), c=LILAC, t=4).line((9.6, 2.8), (13.2, 6.4), c=TEAL, t=2.4)
    return p.line((7, 4.4), (7, 11.6), c=TEAL, t=2.4).line((8, 8), (12, 8), c=LILAC, t=4.4).line((12.6, 5), (12.6, 11), c=TEAL, t=2.4)


def big():
    """The pictures for bigger sizes, see sdk/include/reactos/pawstrip.h."""
    go = 'base/applications/regedit/res/go-'
    jobs = [(p, n, s, h) for p, n, s, h in STRIPS if 'browseui' in p and s > 16] + [(go + 'normal.bmp', ['next'], 20, 0), (go + 'hot.bmp', ['next'], 20, 1)]
    for path, names, size, hot in jobs + [('dll/win32/browseui/res/barbtn.bmp', ['loose', 'cross', 'stuck'], 13, 0)]:
        for step in (2, 3):
            s = size * step
            im = Image.new('RGBA', (s * len(names), s))
            for i, n in enumerate(names):
                im.paste(draw(n, s, hot), (i * s, 0))
            save32(ROOT / path.replace('.bmp', f'x{step}.bmp'), im)


def main():
    if '--big' in sys.argv:
        return big()
    if '--sheet' in sys.argv:
        S = Image.new('RGB', (48 * 48, 48 * 6), '#24174e')
        S.paste('#ece8f5', (0, 144, 48 * 48, 288))
        for y in (0, 144):
            for row, size in ((0, 24), (1, 16)):
                for i, n in enumerate(WINDOW):
                    im = draw(n, size)
                    S.paste(im, (i * 48 + 10, y + row * 36 + 6), im)
            for i, n in enumerate(WEB + EDIT):
                im = draw(n, 24)
                S.paste(im, (i * 48 + 10, y + 78), im)
        return S.save(sys.argv[2])
    for path, names, size, hot in STRIPS:
        old = Image.open(ROOT / path).size
        assert old == (size * len(names), size), (path, old, len(names))
        im = Image.new('RGBA', old)
        for i, n in enumerate(names):
            im.paste(draw(n, size, hot), (i * size, 0))
        save32(ROOT / path, im)
    big()
    # the badge in the corner of folder windows: 32 steps of 22 pixels, a quiet paw
    paw = icons.shrink(icons.art('help'), 18, 18)
    im = Image.new('RGBA', (22, 704))
    for i in range(32):
        im.paste(paw, (2, i * 22 + 2))
    save32(ROOT / 'dll/win32/browseui/res/240.bmp', im)
    # pin, close and unpin on the side panels: lilac signs instead of black ones
    path = ROOT / 'dll/win32/browseui/res/barbtn.bmp'
    a = np.asarray(Image.open(path).convert('RGB')).copy()
    a[(a == 0).all(-1)] = (150, 125, 215)
    Image.fromarray(a).save(path)
    for rc in ('dll/win32/browseui/browseui.rc', 'dll/win32/shell32/shell32.rc', 'dll/win32/comctl32/comctl32.rc', 'dll/win32/comctl32/rsrc.rc'):
        if (ROOT / rc).exists():
            (ROOT / rc).touch()


if __name__ == '__main__':
    main()
