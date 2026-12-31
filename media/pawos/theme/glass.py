"""The rounded way of drawing a theme (Moon Glass and the looks after it). make_theme.py calls paint() and style_sheet().

DEFAULTS are Moon Glass's own values; a look in make_theme.py only names what it does differently.
The panels are solid for now: the colors are what the see-through ones look like over the lake wallpaper.
"""
import re
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw

K = 8  # drawn this many times bigger, then shrunk for smooth edges
F = 1  # the size of everything: 1 = 100 %, 2 = 200 %. All numbers below are for 100 %
ICONS = Path(__file__).resolve().parents[1] / 'icons' / 'art'
DEFAULTS = dict(
    white='#ffffff',         # what a button turns towards when it gets lighter
    hot_text='#ffffff',      # letters on a button or menu line under the pointer
    pick_text='#ffffff',     # letters on what is selected
    do_text='#07222e',       # letters and check marks on the main button
    title_text='#ffffff', title_text_off=None,
    start_text='#ffffff', bar_text='#ffffff',
    tint='#d6c4ff', soft=.20, line=.55,           # buttons and their outline: this much tint over the face
    thumb='#b9a5ee', thumb_mix=.42,               # scroll bar
    plate='#ffffff', plate_alpha=.13, plate_edge=.30, sign='#ffffff',  # the small title bar buttons
    plate_off=.08, sign_off=None,
    close=None,              # the button that closes a window; None = the same as go
    bar_plate='#ffffff', bar_on='#9678f0', bar_on_edge='#c8b4ff', bar_on_alpha=.32, mark=None,  # taskbar buttons
    flash_edge='#ffb0d6',
    seam=True,               # the title bar melts into the window; False = it ends with a clean line
    r=10, rb=6, rs=14,       # corners: windows, buttons, Start
    dark3d='#0a0422', desk3d='#120a2e', shadow='#0a0422',
    hot=.22,                 # how much color the pointer adds
    clear=None,              # real glass: how solid the title bar, a resting one, the edges and the taskbar are.
                             # What shines through is the blurred wallpaper (dll/win32/uxtheme/glass.c)
)


def full(L):
    L = {**DEFAULTS, **L}
    L['close'] = L['close'] or L['go']
    L['mark'] = L['mark'] or L['teal']
    L['title_text_off'] = L['title_text_off'] or L['sub']
    L['sign_off'] = L['sign_off'] or L['sign']
    return L


def P(v):
    """So many pixels at this size."""
    return int(v * F + .5)


def T():
    """How thick a thin line is: always whole pixels, so it stays sharp."""
    return max(1, int(F + .3))


def new(mode, size, *a):
    return Image.new(mode, (P(size[0]), P(size[1])), *a)


def rule(d, x0, y0, x1, y1, c):
    """A thin line. The one at the far end of a picture stays at its far end."""
    a = lambda v: 0 if v == 0 else P(v + 1) - T()
    if y0 == y1:
        d.rectangle((P(x0), a(y0), P(x1 + 1) - 1, a(y0) + T() - 1), c)
    else:
        d.rectangle((a(x0), P(y0), a(x0) + T() - 1, P(y1 + 1) - 1), c)


hexa = lambda h: tuple(int(h[i:i + 2], 16) for i in (1, 3, 5))


def mix(a, b, f):
    a, b = (hexa(c) if isinstance(c, str) else c for c in (a, b))
    return tuple(round(x * (1 - f) + y * f) for x, y in zip(a, b))


def shrink(im, w, h):
    return im.convert('RGBa').resize((w, h), Image.BOX).convert('RGBA')


def plate(w, h, r, colors=None, edge=None, alpha=1.0, inset=0, line=None, under=None, shine=0, corners=(1, 1, 1, 1)):
    """A rounded plate. colors: top to bottom. edge: outline color. under: short glowing line at the bottom."""
    W, H = P(w) * K, P(h) * K
    out = Image.new('RGBA', (W, H))
    gap = P(inset) * K
    box = [gap, gap, W - gap - 1, H - gap - 1]
    k = K * F
    corners = [bool(c) for c in corners]
    if colors:
        y = np.linspace(0, 1, H)
        stops = np.linspace(0, 1, len(colors))
        cs = [hexa(c) if isinstance(c, str) else c for c in colors]
        col = np.stack([np.interp(y, stops, [c[i] for c in cs]) for i in range(3)], -1)
        fill = Image.fromarray(np.repeat(col[:, None], W, 1).round().astype('uint8'), 'RGB').convert('RGBA')
        m = Image.new('L', (W, H))
        ImageDraw.Draw(m).rounded_rectangle(box, r * k, round(255 * alpha), corners=corners)
        fill.putalpha(m)
        out.alpha_composite(fill)
    if edge:
        e = Image.new('RGBA', (W, H))
        c, a = edge if isinstance(edge, tuple) and len(edge) == 2 else (edge, 1.0)
        ImageDraw.Draw(e).rounded_rectangle(box, r * k, None, (hexa(c) if isinstance(c, str) else c) + (round(255 * a),),
                                            width=T() * K, corners=corners)
        out.alpha_composite(e)
    if shine:
        e = Image.new('RGBA', (W, H))
        ImageDraw.Draw(e).line(((inset + r) * k, (inset + 1.5) * k, W - (inset + r) * k, (inset + 1.5) * k),
                               (255, 255, 255, round(255 * shine)), T() * K)
        out.alpha_composite(e)
    if under:
        ImageDraw.Draw(out).rounded_rectangle((r * k, H - P(3) * K, W - r * k, H - 1), k, hexa(under) + (255,))
    return shrink(out, P(w), P(h))


def stack(ims):
    out = Image.new('RGBA', (ims[0].width, sum(i.height for i in ims)))
    y = 0
    for i in ims:
        out.paste(i, (0, y))
        y += i.height
    return out


def on(color, im):
    """The same picture on a solid color, for parts that can't be see-through."""
    out = Image.new('RGBA', im.size, (hexa(color) if isinstance(color, str) else color) + (255,))
    out.alpha_composite(im)
    return out.convert('RGB')


def glyph(kind, w, h, color, u=1.0, alpha=1.0):
    """The small signs: thick strokes with round ends."""
    im = Image.new('RGBA', (P(w) * K, P(h) * K))
    d = ImageDraw.Draw(im)
    c = (hexa(color) if isinstance(color, str) else color) + (round(255 * alpha),)
    cx, cy, k = P(w) * K / 2, P(h) * K / 2, K * u * F

    def line(*p, t=1.8):
        q = [(cx + x * k, cy + y * k) for x, y in p]
        d.line(q, c, round(t * k), joint='curve')
        r = t * k / 2
        for x, y in (q[0], q[-1]):
            d.ellipse((x - r, y - r, x + r, y + r), c)
    if kind == 'close':
        line((-3.4, -3.4), (3.4, 3.4)); line((3.4, -3.4), (-3.4, 3.4))
    elif kind == 'min':
        line((-3.8, 3), (3.8, 3))
    elif kind == 'max':
        d.rounded_rectangle((cx - 4.6 * k, cy - 4.2 * k, cx + 4.6 * k, cy + 4.2 * k), 1.6 * k, None, c, round(1.5 * k))
        d.rectangle((cx - 4 * k, cy - 3.6 * k, cx + 4 * k, cy - 1.6 * k), c)
    elif kind == 'restore':
        d.rounded_rectangle((cx - 4.8 * k, cy - 1.6 * k, cx + 2 * k, cy + 4.6 * k), 1.2 * k, None, c, round(1.4 * k))
        line((-2, -4), (3.4, -4), (4.2, -3.2), (4.2, 1.6), t=1.4)
    elif kind == 'help':
        d.arc((cx - 3.2 * k, cy - 5 * k, cx + 3.2 * k, cy + 1.4 * k), 180, 90, c, round(1.8 * k))
        line((0, .6), (0, 1.8)); line((0, 4.4), (0, 4.5), t=2)
    elif kind in ('up', 'down', 'left', 'right'):
        p = {'up': ((-3, 1.6), (0, -1.6), (3, 1.6)), 'down': ((-3, -1.6), (0, 1.6), (3, -1.6)),
             'left': ((1.6, -3), (-1.6, 0), (1.6, 3)), 'right': ((-1.6, -3), (1.6, 0), (-1.6, 3))}[kind]
        line(*p, t=1.7)
    elif kind == 'check':
        line((-3.2, .2), (-1, 2.6), (3.4, -2.6), t=2)
    elif kind == 'bar':
        line((-2.8, 0), (2.8, 0), t=2)
    elif kind == 'dot':
        d.ellipse((cx - 2.6 * k, cy - 2.6 * k, cx + 2.6 * k, cy + 2.6 * k), c)
    elif kind == 'plus':
        line((-2, 0), (2, 0), t=1.3); line((0, -2), (0, 2), t=1.3)
    elif kind == 'minus':
        line((-2, 0), (2, 0), t=1.3)
    return shrink(im, P(w), P(h))


def over(*ims):
    out = ims[0].copy()
    for i in ims[1:]:
        out.alpha_composite(i, ((out.width - i.width) // 2, (out.height - i.height) // 2))
    return out


def sideways(im):
    return im.transpose(Image.ROTATE_90)


def paint(L, out, save, load):
    """Everything the grey theme's recolored pictures don't already do. The pictures in out/ are recolored already."""
    L = full(L)
    MAGENTA = (255, 0, 255)
    put = lambda name, im: save(out / f'NORMAL_{name}.bmp', im)
    text, face, page, edge, teal = L['text'], L['face'], L['page'], L['edge'], L['teal']
    white = hexa(L['white'])
    soft = mix(face, L['tint'], L['soft'])
    line = mix(face, L['tint'], L['line'])

    def key(im, back):
        """Hard see-through corners, for window outlines: a pixel is in or out."""
        a = np.asarray(im)
        rgb = np.asarray(on(back, im)).copy()
        rgb[a[..., 3] < 128] = MAGENTA
        return Image.fromarray(rgb, 'RGB')

    # push buttons: normal, pointer on it, pressed, off, the one Enter presses
    b = dict(w=22, h=23, r=L['rb'])
    do = L['do']
    put('BUTTON', stack([
        plate(**b, colors=[mix(soft, white, .06), soft], edge=line),
        plate(**b, colors=[mix(soft, teal, .22), mix(soft, teal, .14)], edge=teal),
        plate(**b, colors=[mix(face, teal, .12), mix(face, teal, .22)], edge=teal),
        plate(**b, colors=[mix(face, soft, .35)], edge=mix(face, line, .45)),
        plate(**b, colors=do, edge=do[-1], shine=.55)]))
    states = [(mix(face, soft, .8), line), (mix(soft, teal, .22), teal), (mix(face, teal, .25), teal), (mix(face, soft, .3), mix(face, line, .4))]

    # check boxes and round ones: empty, ticked, half
    for s in (13, 16, 25):
        cells = []
        for mark in (None, 'check', 'bar'):
            for i, (f, e) in enumerate(states):
                off = i == 3
                on_ = mark and not off
                p = plate(s, s, s * .27, [do[0], do[2]] if on_ else [L['field']], do[2] if on_ else e)
                if mark:
                    p = over(p, glyph(mark, s, s, L['do_text'] if not off else L['dim'], s / 13))
                cells.append(p)
        put(f'CHECKBOX{s}', on(face, stack(cells)))
    cells = []
    for dot in (False, True):
        for i, (f, e) in enumerate(states):
            p = plate(15, 15, 6.5, [do[0], do[2]] if dot and i < 3 else [L['field']], do[2] if dot and i < 3 else e, inset=1)
            cells.append(over(p, glyph('dot', 15, 15, L['do_text'] if i < 3 else L['dim'])) if dot else p)
    put('RADIOBUTTON13', stack(cells))

    # arrows in lists, number boxes and scroll bars
    put('COMBOBUTTON', on(L['field'], stack([plate(18, 16, 4, [f], None, inset=1) for f, _ in states])))
    keyed = lambda im: key(im, soft)
    arrow = lambda n, w, h: keyed(stack([glyph(n, w, h, text if i < 3 else L['dim'], .8) for i in range(4)]))
    put('COMBOBUTTONGLYPH', arrow('down', 9, 7))
    for part, g, w, h in (('UP', 'up', 7, 6), ('DOWN', 'down', 7, 6), ('LEFT', 'left', 6, 7), ('RIGHT', 'right', 6, 7)):
        put(f'SPIN{part}GLYPH', keyed(stack([glyph(g, w, h, text if i < 3 else L['dim'], .62) for i in range(4)])))
        put(f'SPINBUTTONBACKGROUND{part}', on(L['field'], stack([plate(15, 16, 4, [f], e) for f, e in states])))
    order = ('up', 'down', 'left', 'right')
    tones = (L['sub'], teal, L['hot_text'], L['dim'])
    for name, s, u in (('SCROLLARROWGLYPHS', 9, .8), ('SCROLLARROWGLYPHSSMALL', 7, .65), ('TASKBANDSCROLLARROWGLYPHS', 10, .8)):
        put(name, keyed(stack([glyph(g, s, s, t, u) for g in order for t in tones])))
    track = L['track']
    put('SCROLLARROWS', on(track, stack([plate(15, 15, 4, [c] if c else None, inset=1)
                                         for _ in order for c in (None, soft, mix(soft, teal, .3), None)])))
    put('TASKBANDSCROLLARROWS', on(face, stack([plate(17, 17, 4, [soft], line) for _ in range(16)])))
    for name, size in (('SCROLLSHAFTVERTICAL', (15, 68)), ('SCROLLSHAFTHORIZONTAL', (17, 60)),
                       ('TASKBANDSCROLLSHAFTVERTICAL', (17, 68)), ('TASKBANDSCROLLSHAFTHORIZONTAL', (17, 68))):
        put(name, new('RGB', size, hexa(track)))
    thumbs = (mix(track, L['thumb'], L['thumb_mix']), mix(track, teal, .62), teal, mix(track, L['thumb'], .15))
    v = stack([plate(15, 22, 4.5, [c], inset=3) for c in thumbs])
    h = stack([plate(22, 15, 4.5, [c], inset=3) for c in thumbs])
    for pre in ('', 'TASKBAND'):
        put(pre + 'SCROLLTHUMBVERTICAL', on(track, v))
        put(pre + 'SCROLLTHUMBHORIZONTAL', on(track, h))
        for part in ('VERTICAL', 'HORIZONTAL'):  # no ridges on the thumb
            f = f'{pre}SCROLLTHUMBGRIPPER{part}'
            put(f, new('RGB', load(out / f'NORMAL_{f}.bmp').size, MAGENTA))

    # tabs: normal, pointer on it, chosen, off, focused
    def tab(top=False):
        up = dict(w=18, h=18, r=5, corners=(1, 1, 0, 0))
        chosen = plate(**up, colors=[mix(face, teal, .20), face], edge=mix(face, teal, .75))
        a = np.asarray(chosen).copy()
        a[-T():, T():-T()] = hexa(face) + (255,)  # open at the bottom, one with the page
        return key(stack([plate(**up, colors=[mix(page, soft, .55), mix(page, soft, .35)], edge=edge),
                          plate(**up, colors=[mix(soft, teal, .22), mix(page, soft, .5)], edge=teal),
                          Image.fromarray(a, 'RGBA'),
                          plate(**up, colors=[page], edge=mix(page, edge, .5)),
                          Image.fromarray(a, 'RGBA')]), face)
    for n in ('', 'BOTH', 'LEFT', 'RIGHT', 'TOP', 'TOPBOTH', 'TOPLEFT', 'TOPRIGHT'):
        put('TABITEM' + n, tab())
    pane = new('RGB', (48, 48), hexa(face))
    rule(ImageDraw.Draw(pane), 0, 0, 47, 0, hexa(edge))  # one line below the tabs, no box around the page
    put('TABPANEEDGE', pane)
    put('TABBACKGROUND', new('RGB', (10, 600), hexa(face)))
    # no box around a group: its name and one thin line beside it are enough
    a = np.zeros((P(20), P(22), 4), 'uint8')
    a[:T(), P(10):] = hexa(edge) + (255,)  # the name stands where it begins
    put('GROUPBOX', key(Image.fromarray(a, 'RGBA'), face))

    # tool bars, list headings, status bar: flat, with one thin line
    def tool(w, h, back, **kw):
        n = new('RGBA', (w, h))
        return key(stack([n, plate(w, h, 5, [mix(back, soft, .9)], line, **kw), plate(w, h, 5, [mix(back, teal, .25)], teal, **kw), n,
                          plate(w, h, 5, [mix(back, teal, .18)], mix(back, teal, .6), **kw), plate(w, h, 5, [mix(back, teal, .3)], teal, **kw)]), back)
    for pre in ('TOOLBARBUTTONS', 'EXPLORERBARTOOLBARBUTTONS'):
        for n in ('', 'SPLIT', 'SPLITDROPDOWN'):
            w, h = load(out / f'NORMAL_{pre}{n}.bmp').size
            put(pre + n, tool(w, h // 6, face))
    put('PLACEBARBUTTONS', tool(24, 25, page))
    put('PLACEBARBACKGROUND', new('RGB', (17, 17), hexa(page)))
    for n in ('TOOLBARBACKGROUND', 'EXPLORERBARTOOLBARBACKGROUND', 'STATUSBACKGROUND'):
        w, h = load(out / f'NORMAL_{n}.bmp').size
        im = new('RGB', (w, h), hexa(face))
        if n != 'STATUSBACKGROUND':
            rule(ImageDraw.Draw(im), 0, h - 1, w, h - 1, mix(face, edge, .5))
        put(n, im)
    heads = []
    for c in (mix(page, soft, .35), mix(page, teal, .25), mix(page, teal, .38), mix(page, soft, .35), mix(page, soft, .45)):
        im = new('RGB', (18, 18), c)
        d = ImageDraw.Draw(im)
        rule(d, 0, 17, 17, 17, hexa(edge)); rule(d, 17, 3, 17, 14, hexa(edge))
        heads.append(im.convert('RGBA'))
    put('LISTVIEWHEADER', stack(heads).convert('RGB'))
    put('LISTVIEWHEADERBACKGROUND', heads[0].crop((P(4), 0, P(8), P(18))).convert('RGB'))
    put('TREEEXPANDCOLLAPSE', on(page, stack([over(plate(9, 9, 2.5, [soft], line), glyph(g, 9, 9, text)) for g in ('plus', 'minus')])))

    # progress and sliders
    bar = L['bar_fill']
    put('PROGRESSTRACK', on(face, plate(61, 14, 4, [L['field']], edge)))
    put('PROGRESSTRACKVERT', on(face, plate(13, 61, 4, [L['field']], edge)))
    im = key(plate(24, 18, 3, bar, None, shine=.5), page)
    put('PROGRESSCHUNK', im)
    put('PROGRESSCHUNKVERT', im.transpose(Image.ROTATE_90))
    put('SLIDERTRACK', on(face, plate(6, 12, 2, [L['field']], edge)))
    put('SLIDERTRACKVERT', plate(12, 6, 2, [L['field']], edge))
    knob = lambda w, h: stack([plate(w, h, min(w, h) * .42, c, e) for c, e in
                               ((do, do[2]), ([mix(c, white, .35) for c in do], do[1]), ([do[2], do[1]], white),
                                ([mix(face, soft, .7)], edge), (do, white))])
    for f in out.glob('NORMAL_TRACKBAR*.bmp'):
        im = load(f)
        k = knob(im.width, im.height // 5)
        save(f, k if im.mode == 'RGBA' else key(k, do[1]))

    # windows: the title bar runs into the window without a seam
    cap = L['caption']
    both = (cap, L['rim'], face), (L['caption_off'], mix(L['rim'], face, .45), face)

    def caption(h, r, top, rim, end):
        im = key(plate(32, h * 2, r, top + [end] * len(top), rim), top[0])
        im = im.crop((0, 0, P(32), P(h)))
        y = np.linspace(0, 1, P(h))
        stops = np.linspace(0, 1, len(top) + 1)
        cs = [hexa(c) if isinstance(c, str) else c for c in (top + [end] if L['seam'] else top + top[-1:])]
        a = np.asarray(im).copy()
        inside = (a != MAGENTA).any(-1)
        inside[:T()] = False
        edge_px = (np.abs(a.astype(int) - np.array(hexa(rim) if isinstance(rim, str) else rim)).sum(-1) < 60)
        col = np.stack([np.interp(y, stops, [c[i] for c in cs]) for i in range(3)], -1).round().astype('uint8')
        fill = inside & ~edge_px
        a[fill] = np.repeat(col[:, None], P(32), 1)[fill]
        return Image.fromarray(a, 'RGB').convert('RGBA')
    clear = L['clear']

    def see(im, *solid):
        """Real glass: one state below the other, each as solid as named. The magenta corners become holes, the outline stays."""
        a = np.asarray(im.convert('RGBA')).copy()
        h = a.shape[0] // len(solid)
        rims = [np.array(hexa(c) if isinstance(c, str) else c) for c in (both[0][1], both[1][1])]
        for i, s in enumerate(solid):
            part = a[i * h:(i + 1) * h]
            alpha = np.full(part.shape[:2], s * 255)
            alpha[np.abs(part[..., :3].astype(int) - rims[i % 2]).sum(-1) < 24] = 205
            alpha[(part[..., :3] == MAGENTA).all(-1)] = 0
            part[..., 3] = alpha.round()
        return Image.fromarray(a, 'RGBA')
    if clear:
        plain, on_, off_, edge_, bar_ = put, *clear
        solid = dict(FRAMECAPTION=(on_, off_), FRAMECAPTIONMIN=(on_, off_), SMALLFRAMECAPTION=(on_, off_), FRAMEMAXIMIZED=(on_, off_),
                     FRAMELEFT=(edge_, edge_), FRAMERIGHT=(edge_, edge_), FRAMEBOTTOM=(edge_, edge_))
        put = lambda name, im: plain(name, see(im, *solid[name]) if name in solid else im)
    put('FRAMECAPTION', stack([caption(30, L['r'], *c) for c in both]).convert('RGB'))
    put('FRAMECAPTIONMIN', stack([caption(30, L['r'], *c) for c in both]).convert('RGB'))
    put('SMALLFRAMECAPTION', stack([caption(22, round(L['r'] * .7), *c) for c in both]).convert('RGB'))
    flat = []
    for top, rim, end in both:
        im = caption(30, 0, top, rim, end)
        flat.append(im.crop((P(8), T(), P(24), P(30) + T())).resize((P(32), P(30))))
    put('FRAMEMAXIMIZED', stack(flat).convert('RGB'))
    side = []
    for _, rim, end in both:
        im = new('RGB', (5, 16), hexa(end))
        rule(ImageDraw.Draw(im), 0, 0, 0, 15, rim if isinstance(rim, tuple) else hexa(rim))
        side.append(im.convert('RGBA'))
    put('FRAMELEFT', stack(side).convert('RGB'))
    put('FRAMERIGHT', stack([i.transpose(Image.FLIP_LEFT_RIGHT) for i in side]).convert('RGB'))
    foot = []
    for _, rim, end in both:
        im = new('RGB', (32, 5), hexa(end))
        d, c = ImageDraw.Draw(im), rim if isinstance(rim, tuple) else hexa(rim)
        rule(d, 0, 0, 0, 4, c); rule(d, 31, 0, 31, 4, c); rule(d, 0, 4, 31, 4, c)
        foot.append(im.convert('RGBA'))
    put('FRAMEBOTTOM', stack(foot).convert('RGB'))

    def tops(g, hot, w=30, h=22, r=7, u=1.0):
        """Title bar buttons: working window (normal, pointer, pressed, off), then resting window."""
        def one(colors, edge, alpha=1.0, ink=1.0, sign=L['sign']):
            return over(plate(w, h, r, colors, edge, alpha, inset=1), glyph(g, w, h, sign, u, ink))
        pc, pe = L['plate'], L['plate_edge']
        glass_ = lambda a, sign: one([pc] if isinstance(pc, str) else pc, (pc if isinstance(pc, str) else pc[-1], pe), a, sign=sign)
        if hot:  # the one that closes things
            p, w_ = L['close'], '#ffffff'
            live = [one(p, (w_, .35), sign=w_), one([mix(c, w_, .25) for c in p], (w_, .6), sign=w_),
                    one([mix(c, '#000000', .3) for c in p], (w_, .3), sign=w_)]
            rest = [glass_(.10 if L['plate_off'] == .08 else L['plate_off'], L['sign_off']), live[1], live[2]]
        else:
            live = [glass_(L['plate_alpha'], L['sign']), one([hexa(L['mark'])], L['mark'], .45), one([hexa(L['mark'])], L['mark'], .25)]
            rest = [glass_(L['plate_off'], L['sign_off'])] + live[1:]
        gone = one([pc] if isinstance(pc, str) else pc, None, .05, .3)
        return stack(live + [gone] + rest + [gone])
    put('CLOSEBUTTON', tops('close', True))
    for n, g in (('MINBUTTON', 'min'), ('MAXBUTTON', 'max'), ('RESTOREBUTTON', 'restore'), ('HELPBUTTON', 'help')):
        put(n, tops(g, False))
    put('CLOSEGLYPH9', new('RGB', (15, 88), MAGENTA))  # the sign is on the button; this one only sets how wide it gets
    put('SMALLCLOSEBUTTON', tops('close', True, 14, 14, 4, .62))
    put('MDICAPTIONBUTTON', on(face, stack([plate(16, 14, 4, [f], None) for f, _ in states])))
    for n, g in (('CLOSE', 'close'), ('MINIMIZE', 'min'), ('RESTORE', 'restore')):
        put('MDIGLYPH' + n, keyed(stack([glyph(g, 10, 10, text if i < 3 else L['dim'], .7) for i in range(4)])))

    # taskbar: one calm strip, the clock sits right on it
    y = np.linspace(0, 1, P(36))[:, None, None]
    strip = np.array(hexa(L['bar'][0])) * (1 - y) + np.array(hexa(L['bar'][1])) * y
    strip[:T()] = hexa(L['bar_line'])
    strip = np.repeat(strip, P(24), 1).round().astype('uint8')
    im = Image.fromarray(strip, 'RGB')
    if clear:
        a = np.dstack([strip, np.full(strip.shape[:2], round(bar_ * 255), 'uint8')])
        a[:T(), :, 3] = 235
        im = Image.fromarray(a, 'RGBA')
    put('TASKBARBACKGROUND', im.crop((0, 0, P(8), P(36))))
    put('TASKBARBACKGROUNDVERTICAL', sideways(im.crop((0, 0, P(8), P(36)))))
    if clear:  # the clock sits on the taskbar's own glass
        im = Image.new('RGBA', im.size)
        im.putpixel((0, 0), (0, 0, 0, 1))
    put('TASKBARTRAY', im)
    put('TASKBARTRAYVERTICAL', im.transpose(Image.ROTATE_270))
    for n, size in (('TOP', (15, 2)), ('BOTTOM', (15, 2)), ('LEFT', (2, 15)), ('RIGHT', (2, 15))):
        put(f'TASKBARSIZINGBAR{n}', new('RGB', size, hexa(L['bar_line'])))
    t = dict(w=26, h=26, r=7)
    bp, on_c, mark = L['bar_plate'], L['bar_on'], L['mark']
    states = [plate(**t, colors=[bp], edge=(bp, .14), alpha=.08), plate(**t, colors=[bp], edge=(bp, .3), alpha=.17),
              plate(**t, colors=[on_c], edge=(mark, .8), alpha=.3), plate(**t, colors=[bp], alpha=.04),
              plate(**t, colors=[on_c], edge=(L['bar_on_edge'], .5), alpha=L['bar_on_alpha'], under=mark),
              plate(**t, colors=[on_c], edge=(L['bar_on_edge'], .8), alpha=L['bar_on_alpha'] * 1.5, under=mark)]
    empty = new('RGBA', (26, 26))
    empty.putpixel((0, 0), (0, 0, 0, 1))
    for n in ('', 'VERTICAL'):
        put('TASKBANDBUTTON' + n, stack(states))
        put('TASKBANDBUTTONNOEDGE' + n, stack([empty] + states[1:3] + [empty] + states[4:]))
    for n in ('', 'GROUPMENU'):
        put('TASKBANDFLASHBUTTON' + n, plate(**t, colors=L['go'], edge=(L['flash_edge'], .9)))
    go = []
    orb = Image.open(ICONS / 'help.png').convert('RGBA')
    orb = orb.crop(orb.getchannel('A').point(lambda a: 255 * (a > 8)).getbbox())
    w_ = (255, 255, 255)
    for f, c in ((0, w_), (.18, w_), (.25, (0, 0, 0))):
        im = plate(100, 36, L['rs'], [mix(k, c, f) for k in L['go']], (w_, .28), inset=3, shine=.45)
        im.alpha_composite(orb.convert('RGBa').resize((P(24), P(24)), Image.LANCZOS).convert('RGBA'), (P(7), P(6)))
        go.append(im)
    put('STARTBUTTON', stack(go))
    if F == 1:
        stack(go).save(out / 'NORMAL_STARTBUTTON.png')  # builds for newer Windows versions take this one

    for n, wide in (('SHOWDESKTOP', False), ('SHOWDESKTOPVERTICAL', True)):  # normal, pointer on it, pressed
        w, h = load(out / f'NORMAL_{n}.bmp').size
        put(n, stack([new('RGBA', (w, h // 3), mix(L['bar'][0], bp, f) + (255,)) for f in (.06, .25, .15)]).convert('RGB'))

    # menus
    hot = plate(46, 22, 5, [mix(page, teal, .30), mix(page, teal, .24)], mix(page, teal, .8), inset=1)
    red = new('RGB', (46, 22), (255, 0, 0))
    menu = out / 'NORMAL_STARTGROUPTOOLBARBUTTON.bmp'
    save(menu, Image.fromarray(np.vstack([np.asarray(red)] + [np.asarray(on(page, hot))] * 2), 'RGB'))
    put('STARTGROUPBACKGROUND', new('RGB', (46, 22), hexa(page)))
    put('TASKBANDHOVER', on(page, stack([new('RGBA', (30, 23)), plate(30, 23, 5, [mix(page, teal, .3)], teal), plate(30, 23, 5, [mix(page, teal, .3)], teal)])))
    for n in ('NORMALGROUPHEAD', 'SPECIALGROUPHEAD'):
        put(n, new('RGB', (32, 28), hexa(face)))
    for n in ('NORMALGROUPBACKGROUND', 'SPECIALGROUPBACKGROUND', 'EXPLORERBARHEADERBACKGROUND'):
        put(n, new('RGB', load(out / f'NORMAL_{n}.bmp').size, hexa(face)))


def style_sheet(L, text):
    """Dark letters become light, light areas become dark."""
    L = full(L)
    grey = [(0, L['text']), (.3, L['text']), (.55, L['sub']), (.7, L['edge']), (.9, L['edge']), (.93, L['face']), (.985, L['face']), (1, L['page'])]

    def recolor(m):
        name, vals = m.group(1), [int(v) for v in m.group(2).split()]
        low = name.strip().lower()
        if low == 'transparentcolor' or low.endswith('hint'):
            return m.group(0)
        g = sum(v * f for v, f in zip(vals, (.3, .59, .11))) / 255
        if 'shadow' in low and low != 'edgeshadowcolor':
            return f'{name}= %d %d %d' % hexa(L['shadow'])
        if 'textcolor' in low and g > .8:
            return f'{name}= %d %d %d' % hexa(L['bar_text'])
        new = [round(float(np.interp(g, [s for s, _ in grey], [hexa(c)[i] for _, c in grey]))) for i in range(3)]
        return f'{name}= {new[0]} {new[1]} {new[2]}'
    text = re.sub(r'(?m)^(\w*(?:color|color1|color2)\w* *)= *(\d+ \d+ \d+)', recolor, text, flags=re.I)
    # letters: the rounded ones, one step bigger than the old theme's
    text = re.sub(r'(?mi)^(\w*font) *= *Tahoma, *(\d+)', lambda m: f'{m.group(1)} = {L["font"]}, {int(m.group(2)) + 1}', text)
    # no shadow behind plain text, it only smears light letters on a dark page
    text = re.sub(r'(?mi)^textshadow(offset|type|color) *=.*\n', '', text)
    return text


def bigger(text, f):
    """Large (1.25) and extra large (1.5) letters, and everything that has to grow with them."""
    if f == 1:
        return text
    text = re.sub(r'(?mi)^(\w*font *= *[\w ]+, *)(\d+)', lambda m: m[1] + str(int(int(m[2]) * f + .5)), text)
    return re.sub(r'(?mi)^((?:SM)?CaptionBar(?:Height|Width)|Scrollbar(?:Height|Width)|Menu(?:Bar)?(?:Height|Width)) *= *(\d+)',
                  lambda m: f'{m[1]} = {round(int(m[2]) * (1 + (f - 1) * .8))}', text)


def SHEET(L):
    L = full(L)
    parts = ('Window.Caption', 'Window.MinCaption', 'Window.MaxCaption', 'Window.SmallCaption',
             'Window.FrameLeft', 'Window.FrameRight', 'Window.FrameBottom',
             *('TaskBar.Background' + n for n in ('Bottom', 'Top', 'Left', 'Right')))
    # the color behind the glass where there is no wallpaper to show
    real = [(p, dict(Composited='true', FillColorHint=L['bar'][1] if 'TaskBar' in p else L['caption'][-1])) for p in parts] if L['clear'] else []
    return real + [
        ('SysMetrics', dict(
            ActiveCaption=L['caption'][0], GradientActiveCaption=L['caption'][-1], CaptionText=L['title_text'],
            InactiveCaption=L['caption_off'][0], GradientInactiveCaption=L['caption_off'][-1], InactiveCaptionText=L['title_text_off'],
            Background=L['background'], Btnface=L['face'], BtnHighlight=L['edge'], BtnShadow=L['edge'], DkShadow3d=L['dark3d'],
            Light3d=L['face'], BtnText=L['text'], MenuBar=L['face'], Menu=L['page'], MenuText=L['text'], MenuHilight=L['pick'],
            Highlight=L['pick'], HighlightText=L['pick_text'], HotTracking=L['teal'], GrayText=L['dim'], Window=L['page'],
            WindowText=L['text'], WindowFrame=L['edge'], InfoBk=L['face'], InfoText=L['text'], Scrollbar=L['track'],
            ActiveBorder=L['face'], InactiveBorder=L['face'], AppWorkSpace=L['desk3d'], AlternateBtnFace=L['page'],
            CaptionBarHeight='26', CaptionBarWidth='26', SMCaptionBarHeight='20')),
        ('ItemsView', dict(FillColor=L['face'], TextColor=L['text'])),  # LibreOffice asks for it
        ('Window.Caption', dict(SizingMargins='12, 12, 12, 3', TransparentColor='255 0 255', TextColor=L['title_text'])),
        ('Window.Caption(Inactive)', dict(TextColor=L['title_text_off'])),
        ('Window.CloseButton', dict(FillColorHint=L['close'][1])),  # the Start menu's power button follows it
        ('Window.MaxCaption', dict(SizingMargins='4, 4, 4, 3')),
        ('Window.MinCaption', dict(SizingMargins='12, 12, 12, 3')),
        ('Window.SmallCaption', dict(SizingMargins='8, 8, 8, 3', Transparent='true', TransparentColor='255 0 255')),
        ('Window.FrameLeft', dict(SizingMargins='2, 0, 0, 0')), ('Window.FrameRight', dict(SizingMargins='0, 2, 0, 0')),
        ('Window.SmallFrameLeft', dict(SizingMargins='2, 0, 0, 0')), ('Window.SmallFrameRight', dict(SizingMargins='0, 2, 0, 0')),
        ('Button.Pushbutton', dict(TextColor=L['text'])), ('Button.Pushbutton(Normal)', dict(TextColor=L['text'])),
        ('Button.Pushbutton(Hot)', dict(TextColor=L['hot_text'])), ('Button.Pushbutton(Pressed)', dict(TextColor=L['hot_text'])),
        ('Button.Pushbutton(Defaulted)', dict(TextColor=L['do_text'])), ('Button.Pushbutton(Disabled)', dict(TextColor=L['dim'])),
        ('Button.Checkbox(Checkeddisabled)', dict(TextColor=L['dim'])), ('Button.Checkbox(Mixeddisabled)', dict(TextColor=L['dim'])),
        ('Button.Checkbox(Uncheckeddisabled)', dict(TextColor=L['dim'])), ('Button.Radiobutton(Checkeddisabled)', dict(TextColor=L['dim'])),
        ('Button.Radiobutton(Uncheckeddisabled)', dict(TextColor=L['dim'])), ('Button.Groupbox', dict(TextColor=L['head'], SizingMargins='10, 6, 6, 6')),
        ('Edit', dict(BorderColor=L['edge'], FillColor=L['field'])), ('Combobox', dict(BorderColor=L['edge'], FillColor=L['field'])),
        ('Edit.Edittext(Disabled)', dict(FillColor=L['face'], TextColor=L['dim'])),
        ('Edit.Edittext(ReadOnly)', dict(FillColor=L['face'], TextColor=L['text'])),
        ('Combobox(Disabled)', dict(FillColor=L['face'], BorderColor=L['track'])), ('Combobox(Hot)', dict(BorderColor=L['teal'])),
        ('Progress', dict(FillColor=L['field'])), ('TrackBar', dict(FillColor=L['face'], BorderColor=L['face'])),
        ('ExplorerBar.NormalGroupHead', dict(SizingMargins='3, 3, 3, 3', TextColor=L['teal'])),
        ('ExplorerBar.SpecialGroupHead', dict(SizingMargins='3, 3, 3, 3', TextColor=L['teal'])),
        ('Start::Button', dict(SizingType='Stretch', SizingMargins='36, 18, 0, 0', ContentMargins='6, 16, 8, 8', TextColor=L['start_text'],
                               Font=f"{L['font']}, 11, Bold")),
        ('TaskBar.BackgroundBottom', dict(SizingMargins='1, 0, 3, 2')), ('TaskBar.BackgroundTop', dict(SizingMargins='1, 0, 3, 2')),
        ('TaskBar.BackgroundLeft', dict(SizingMargins='3, 2, 0, 0')), ('TaskBar.BackgroundRight', dict(SizingMargins='3, 2, 0, 0')),
        ('TrayNotifyHoriz::TrayNotify.Background', dict(SizingMargins='1, 1, 3, 2', ContentMargins='8, 10, 0, 0')),
        ('TrayNotifyVert::TrayNotify.Background', dict(SizingMargins='3, 2, 1, 1', ContentMargins='0, 0, 8, 10')),
        *((s, dict(SizingMargins='8, 8, 8, 8')) for s in (
            'TaskBand::Toolbar.Button', 'TaskBand::Toolbar.DropdownButton', 'TaskBandVert::Toolbar.Button', 'TaskBandVert::Toolbar.DropdownButton',
            'TaskBar::Toolbar.Button', 'TaskBar::Toolbar.DropdownButton', 'TaskBarVert::Toolbar.Button', 'TaskBarVert::Toolbar.DropdownButton',
            'TaskBar::Rebar.Chevron', 'TaskBar::Rebar.ChevronVert', 'TaskBand.FlashButton', 'TaskBand.FlashButtonGroupMenu')),
        ('StartMenu::Toolbar(Hot)', dict(TextColor=L['hot_text'])), ('StartMenu::MenuBand(Hot)', dict(TextColor=L['hot_text'])),
        ('StartMenu::Toolbar.Button', dict(SizingMargins='7, 7, 7, 7')),
    ]
