#!/usr/bin/env python3
"""Makes a PawOS visual style from the grey Lautus theme that comes with ReactOS.

    python3 make_theme.py midnight-rune      (or moon-glass, or any other name in LOOKS)

Lautus gives the layout. Every picture is recolored, and the parts that make up
the PawOS look (title bars, toe bean buttons, taskbar, Start button) are drawn
here from scratch. A new look only needs a new entry in LOOKS.

Needs Python 3 with Pillow and numpy.
"""
import re, shutil, struct, sys
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw, ImageFilter
import glass as glass_look

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'boot'))
import make_boot as boot  # the paw shape

THEMES = Path(__file__).resolve().parents[2] / 'themes'
SOURCE = THEMES / 'Lautus' / 'lautus.msstyles'

LOOKS = {
    'midnight-rune': dict(
        folder='MidnightRune', file='midnightrune', title='Midnight Rune',
        caption=['#a58fd0', '#5a4488', '#402c6b', '#2f1e55', '#432f70', '#241542'],
        caption_off=['#b9accf', '#8b7dab', '#7d6f9e', '#716292', '#8174a2', '#64567f'],
        frame='#2f1e55', frame_off='#716292',
        bar=['#8f79bf', '#3d2a68', '#2a1a4e', '#1d1039', '#33225a', '#1a0e33'],
        tray=['#8adfd6', '#2f8f98', '#236f80', '#1b5d70', '#2b8590', '#164c5c'],
        start=['#ffa3cb', '#e0407f', '#c22a69', '#a81c58', '#d43c7c', '#8d1448'],
        ring=['#b9a6dc', '#4b3a70'], disc=['#3d2c62', '#160c2a'],
        ink='#241542', mid='#8a78b0', edge='#b9abd6', face='#ece8f5',
        accent='#1f9c98', accent_light='#7fe3d6', bean='#4fe3cf', bean_close='#ff4f9a',
        highlight='#1b8a87', background='#1d1039'),
    # style='glass' is drawn by glass.py. do = the main button, go = Start and close, pick = what is selected
    'moon-glass': dict(
        folder='MoonGlass', file='moonglass', title='Moon Glass', style='glass', font='Nunito',
        text='#f4efff', sub='#d9cef6', dim='#9c8fc4', head='#ff9fce', teal='#55f5e2',
        face='#24174e', page='#1a1040', field='#120a2e', track='#1e1346', edge='#5f4f96', rim='#8674bd',
        caption=['#45348a', '#34266c'], caption_off=['#33265f', '#2a1d55'],
        do=['#a5fff3', '#2fe3d0', '#14bfb2'], go=['#cf2f74', '#b81a5e', '#9c0e4c'], pick='#1d6272',
        bar=['#30216a', '#1b1044'], bar_line='#6d5ab0', bar_fill=['#7dfff0', '#2fe3d0', '#12c9bd'], background='#1d1039'),
}

MAGENTA, RED = (255, 0, 255), (255, 0, 0)
rgb = lambda h: tuple(int(h[i:i + 2], 16) for i in (1, 3, 5))
S = 8  # drawn this many times bigger, then shrunk for smooth edges


def save(path, im):
    """Plain BMP: 32 bits with see-through edges, or 24 bits without."""
    w, h = im.size
    if im.mode == 'RGBA':
        bits, a = 32, np.asarray(im)[::-1, :, [2, 1, 0, 3]].tobytes()
    else:
        bits, row = 24, np.asarray(im.convert('RGB'))[::-1, :, ::-1]
        pad = np.zeros((h, -w * 3 % 4), 'uint8')
        a = np.hstack([row.reshape(h, w * 3), pad]).tobytes()
    head = struct.pack('<2sIHHI', b'BM', 54 + len(a), 0, 0, 54)
    info = struct.pack('<IiiHHIIiiII', 40, w, h, 1, bits, 0, len(a), 2835, 2835, 0, 0)
    Path(path).write_bytes(head + info + a)


def load(path):
    b = path.read_bytes()
    w, h, _, bits, comp = struct.unpack('<iiHHI', b[18:34])
    off = struct.unpack('<I', b[10:14])[0]
    if bits == 32 and comp == 0:
        a = np.frombuffer(b, 'uint8', w * h * 4, off).reshape(h, w, 4)[::-1]
        if a[..., 3].any():
            return Image.fromarray(a[..., [2, 1, 0, 3]].copy(), 'RGBA')
        return Image.fromarray(a[..., [2, 1, 0]].copy(), 'RGB')
    if bits == 8 and comp == 0:  # Pillow trips over short or padded files
        n = struct.unpack('<I', b[46:50])[0] or 256
        pal = np.frombuffer(b, 'uint8', n * 4, 14 + struct.unpack('<I', b[14:18])[0]).reshape(n, 4)
        st = (w + 3) & ~3
        px = np.frombuffer(b.ljust(off + st * h, b'\0'), 'uint8', st * h, off).reshape(h, st)[::-1, :w]
        return Image.fromarray(pal[px][..., [2, 1, 0]].copy(), 'RGB')
    return Image.open(path).convert('RGB')


def ramp(im, stops):
    """Grey picture to colored picture. Pure magenta and pure red mean see-through and stay."""
    a = np.asarray(im).astype(float)
    p = a[..., :3]
    key = ((p == MAGENTA) | (p == RED)).all(-1) | (p == MAGENTA).all(-1) | (p == RED).all(-1)
    grey = p @ [.3, .59, .11] / 255
    x = [s for s, _ in stops]
    out = np.stack([np.interp(grey, x, [rgb(c)[i] for _, c in stops]) for i in range(3)], -1)
    out[key] = p[key]
    if a.shape[-1] == 4:
        out = np.dstack([out, a[..., 3]])
    return Image.fromarray(out.round().astype('uint8'), im.mode)


def gloss(w, h, c):
    """The shiny two-part bar: light top line, bright upper half, dark lower half."""
    y = np.linspace(0, 1, h)
    col = np.stack([np.interp(y, [0, 1.2 / h, .48, .52, .9, 1], [rgb(k)[i] for k in c]) for i in range(3)], -1)
    return Image.fromarray(np.repeat(col[:, None], w, 1).round().astype('uint8'), 'RGB')


def shift(c, f):
    c = rgb(c) if isinstance(c, str) else c
    return tuple(int(v + (255 - v) * f) if f > 0 else int(v * (1 + f)) for v in c)


def stack(ims):
    out = Image.new(ims[0].mode, (ims[0].width, sum(i.height for i in ims)))
    y = 0
    for i in ims:
        out.paste(i, (0, y))
        y += i.height
    return out


def rounded(w, h, r, corners=(1, 1, 1, 1)):
    m = Image.new('L', (w * S, h * S))
    ImageDraw.Draw(m).rounded_rectangle((0, 0, w * S - 1, h * S - 1), r * S, 255, corners=[bool(c) for c in corners])
    return m.resize((w, h), Image.LANCZOS)


def key_corners(im, r):
    """Window corners are cut by Windows' rules: a pixel is in or out, nothing between."""
    m = np.asarray(rounded(im.width, im.height * 2, r))[:im.height] < 128
    a = np.asarray(im).copy()
    a[m] = MAGENTA
    return Image.fromarray(a, 'RGB')


def bean(color, glyph, w=20, h=20, light=0.0, alpha=1.0, small=False):
    """A toe bean: an oval pad with a shine and a small sign on it."""
    k = S * 2
    W, H = w * k, h * k
    y, x = np.mgrid[0:H, 0:W].astype(float) + .5
    cx, cy, rx, ry = W / 2, H / 2, W * (.44 if not small else .48), H * .48
    d = np.hypot((x - cx) / rx, (y - cy) / ry)
    base = np.array(shift(color, light), float)
    t = np.clip((y - (cy - ry)) / (2 * ry), 0, 1)[..., None]
    col = base * (1.08 - .42 * t)
    shine = np.exp(-(((x - cx * .86) / (rx * .55)) ** 2 + ((y - (cy - ry * .52)) / (ry * .30)) ** 2))[..., None]
    col = col * (1 - .75 * shine) + 255 * .75 * shine
    rim = np.clip((d - .86) / .14, 0, 1)[..., None]
    col = col * (1 - .75 * rim)
    a = (d <= 1) * 255.0 * alpha
    im = Image.fromarray(np.dstack([col.clip(0, 255), a]).astype('uint8'), 'RGBA')
    dr = ImageDraw.Draw(im)
    u = k * (1 if not small else .62)
    dark = (26, 14, 44, int(255 * alpha))
    white = (255, 255, 255, int(255 * alpha))
    box = lambda x0, y0, x1, y1, c: dr.rectangle((cx + x0 * u, cy + y0 * u, cx + x1 * u - 1, cy + y1 * u - 1), c)
    def frame(x0, y0, x1, y1):
        box(x0, y0, x1, y0 + 2, dark); box(x0, y1 - 1, x1, y1, dark)
        box(x0, y0, x0 + 1, y1, dark); box(x1 - 1, y0, x1, y1, dark)
    if glyph == 'close':
        for sx in (1, -1):
            dr.line((cx - 3 * u * sx, cy - 3 * u, cx + 3 * u * sx, cy + 3 * u), white, int(2 * u))
    elif glyph == 'min':
        box(-4, 2, 4, 4, dark)
    elif glyph == 'max':
        frame(-4, -4, 4, 4)
    elif glyph == 'restore':
        frame(-2, -5, 5, 1)
        box(-5, -2, 2, 4, tuple(shift(color, .55)) + (int(255 * alpha),))
        frame(-5, -2, 2, 4)
    elif glyph == 'help':
        dr.arc((cx - 3 * u, cy - 5 * u, cx + 3 * u, cy + 1 * u), 180, 90, dark, int(2 * u))
        box(-1, 0, 1, 2.2, dark); box(-1, 3.4, 1, 5.4, dark)
    # shrink with the see-through part weighed in, so edges do not go dark
    p = np.asarray(im).astype(float)
    al = p[..., 3:] / 255
    pm = np.dstack([p[..., :3] * al, p[..., 3]]).reshape(h, k, w, k, 4).mean((1, 3))
    c = np.divide(pm[..., :3] * 255, pm[..., 3:], out=np.zeros_like(pm[..., :3]), where=pm[..., 3:] > 0)
    return Image.fromarray(np.dstack([c, pm[..., 3]]).clip(0, 255).round().astype('uint8'), 'RGBA')


def beans(color, glyph, off, **kw):
    active = [bean(color, glyph, light=l, **kw) for l in (0, .4, -.3)] + [bean(off, glyph, alpha=.45, **kw)]
    resting = [bean(off, glyph, **kw), bean(color, glyph, light=.4, **kw), bean(color, glyph, light=-.3, **kw),
               bean(off, glyph, alpha=.45, **kw)]
    return stack(active + resting)


def glass(w, h, r, top, bottom, line, alpha):
    """A see-through rounded button for the taskbar."""
    im = Image.new('RGBA', (w, h))
    t = np.linspace(0, 1, h)[:, None, None]
    col = np.array(top, float) * (1 - t) + np.array(bottom, float) * t
    m = np.asarray(rounded(w, h, r)).astype(float)
    inner = np.zeros((h, w))
    inner[1:-1, 1:-1] = np.asarray(rounded(w - 2, h - 2, r - 1)).astype(float)
    edge = (m - inner).clip(0, 255)[..., None] / 255
    a = m[..., None] * (alpha * (1 - edge) + min(1, alpha + .35) * edge)
    c = np.repeat(col, w, 1) * (1 - edge) + np.array(line, float) * edge
    return Image.fromarray(np.dstack([c, a]).clip(0, 255).round().astype('uint8'), 'RGBA')


def start_button(look):
    w, h, out = 100, 34, []
    for light in (0, .22, -.25):
        im = gloss(w, h, ['#%02x%02x%02x' % shift(c, light) for c in look['start']]).convert('RGBA')
        im.putalpha(rounded(w, h, 16, (0, 1, 1, 0)))
        big = Image.new('RGBA', (36 * S, h * S))
        d = ImageDraw.Draw(big)
        cx, cy = 18 * S, 17 * S
        r = 16 * S  # metal ring, light at the top and dark at the bottom
        f = np.linspace(0, 1, h * S)[:, None, None]
        metal = np.array(rgb(look['ring'][0])) * (1 - f) + np.array(rgb(look['ring'][1])) * f
        metal = Image.fromarray(np.repeat(metal, 36 * S, 1).astype('uint8'), 'RGB')
        m = Image.new('L', big.size)
        ImageDraw.Draw(m).ellipse((cx - r, cy - r, cx + r, cy + r), 255)
        big.paste(metal, (0, 0), m)
        r = 13.4 * S
        for i in range(40):
            f = i / 39
            q = r * (1 - f * .9)
            c = tuple(int(b * (1 - f) + a * f) for a, b in zip(shift(look['disc'][0], light), rgb(look['disc'][1])))
            d.ellipse((cx - q, cy - q - f * 3 * S, cx + q, cy + q - f * 3 * S), c + (255,))
        night = np.array(boot.NIGHT, float)
        paw = ((np.asarray(boot.paw(22 * S, (255, 255, 255))).astype(float) - night) / (255 - night)).mean(-1).clip(0, 1)
        paw = Image.fromarray((paw * 255).astype('uint8'))
        big.paste(shift((94, 236, 219), light) + (255,), (round(cx - paw.width / 2), round(cy - paw.height / 2)), paw)
        im.alpha_composite(big.resize((36, h), Image.LANCZOS))
        out.append(im)
    return stack(out)


def paint(look, out):
    L = look
    if L.get('style') == 'glass':
        ramps = [(0, L['text']), (.35, L['text']), (.6, L['sub']), (.85, L['edge']), (.94, L['face']), (1, L['page'])]
        for f in sorted((SOURCE / 'bitmaps').glob('*.bmp')):
            if 'SIZING.bmp' in f.name and 'CAPTION' in f.name:
                shutil.copy(f, out / f.name)
            else:
                save(out / f.name, ramp(load(f), ramps))
        glass_look.paint(L, out, save, load)
        return
    light = [(0, L['ink']), (.35, L['ink']), (.6, L['mid']), (.85, L['edge']), (.94, L['face']), (1, '#ffffff')]
    dark = [(0, L['bar'][3]), (.15, L['bar'][2]), (.35, L['bar'][1]), (.7, L['bar'][0]), (1, '#ffffff')]
    teal = [(0, L['ink']), (.3, L['accent']), (.75, L['accent']), (.86, L['accent_light']), (.95, L['face']), (1, '#ffffff')]
    is_dark = re.compile('TASKBAR|TASKBAND|STARTPANELLOGOFF|STARTUSERPANEL|USERTILE|SHOWDESKTOP|MOREPROGARROW')
    is_teal = re.compile('CHECKBOX|RADIO|PROGRESSCHUNK')
    for f in sorted((SOURCE / 'bitmaps').glob('*.bmp')):
        if 'SIZING.bmp' in f.name and 'CAPTION' in f.name:  # black and white cut-out shapes
            shutil.copy(f, out / f.name)
            continue
        use = teal if is_teal.search(f.name) else dark if is_dark.search(f.name) else light
        if re.search('TASKBANDSCROLL|TASKBANDBACKGROUND|TASKBANDHOVER', f.name):
            use = light
        save(out / f.name, ramp(load(f), use))

    put = lambda name, im: save(out / f'NORMAL_{name}.bmp', im)

    # a touch of teal where the pointer is, and on the button Enter would press
    for name, states in (('BUTTON', {1: .30, 4: .22}), ('COMBOBUTTON', {1: .30}), ('SCROLLTHUMBVERTICAL', {1: .35}),
                         ('SCROLLTHUMBHORIZONTAL', {1: .35}), ('TOOLBARBUTTONS', {1: .22, 4: .30, 5: .35}),
                         ('TOOLBARBUTTONSSPLIT', {1: .22}), ('LISTVIEWHEADER', {1: .20}),
                         *((f'TABITEM{x}', {1: .25}) for x in
                           ('', 'BOTH', 'LEFT', 'RIGHT', 'TOP', 'TOPBOTH', 'TOPLEFT', 'TOPRIGHT'))):
        im = load(out / f'NORMAL_{name}.bmp')
        a = np.asarray(im).astype(float)
        n = {'BUTTON': 5, 'COMBOBUTTON': 4, 'SCROLLTHUMBVERTICAL': 4, 'SCROLLTHUMBHORIZONTAL': 4,
             'TOOLBARBUTTONS': 6, 'TOOLBARBUTTONSSPLIT': 6}.get(name, 5)
        h = a.shape[0] // n
        for s, f in states.items():
            part = a[s * h:(s + 1) * h]
            key = (part[..., :3] == MAGENTA).all(-1) | (part[..., :3] == RED).all(-1)
            tint = part[..., :3] * (1 - f) + np.array(rgb(L['accent_light'])) * f
            part[..., :3] = np.where(key[..., None], part[..., :3], tint)
        put(name, Image.fromarray(a.round().astype('uint8'), im.mode))

    # window title bars and edges: working window first, resting window below it
    both = (L['caption'], L['frame']), (L['caption_off'], L['frame_off'])
    put('FRAMECAPTION', stack([key_corners(gloss(32, 28, c), 9) for c, _ in both]))
    put('FRAMECAPTIONMIN', stack([gloss(32, 28, c) for c, _ in both]))
    put('FRAMEMAXIMIZED', stack([gloss(32, 28, c) for c, _ in both]))
    put('SMALLFRAMECAPTION', stack([key_corners(gloss(32, 22, c), 5) for c, _ in both]))

    def side(flip):
        parts = []
        for _, c in both:
            im = Image.new('RGB', (5, 16), rgb(c))
            for x, f in ((0, -.35), (1, .22), (4, -.2)):
                im.paste(shift(c, f), (x, 0, x + 1, 16))
            parts.append(im.transpose(Image.FLIP_LEFT_RIGHT) if flip else im)
        return stack(parts)
    put('FRAMELEFT', side(False))
    put('FRAMERIGHT', side(True))
    parts = []
    for _, c in both:
        im = Image.new('RGB', (32, 5), rgb(c))
        d = ImageDraw.Draw(im)
        d.line((0, 0, 31, 0), shift(c, -.2)); d.line((0, 4, 31, 4), shift(c, -.35)); d.line((1, 3, 30, 3), shift(c, .1))
        for x, f in ((0, -.35), (1, .22)):
            d.line((x, 0, x, 3), shift(c, f)); d.line((31 - x, 0, 31 - x, 3), shift(c, f))
        parts.append(im)
    put('FRAMEBOTTOM', stack(parts))

    off = '#a79bc2'
    put('CLOSEBUTTON', beans(L['bean_close'], 'close', off))
    for n, g in (('MINBUTTON', 'min'), ('MAXBUTTON', 'max'), ('RESTOREBUTTON', 'restore'), ('HELPBUTTON', 'help')):
        put(n, beans(L['bean'], g, off))
    put('SMALLCLOSEBUTTON', beans(L['bean_close'], 'close', off, w=12, h=13, small=True))

    # taskbar
    put('TASKBARBACKGROUND', gloss(8, 34, L['bar']))
    put('TASKBARBACKGROUNDVERTICAL', gloss(8, 34, L['bar']).transpose(Image.ROTATE_90))
    tray = gloss(24, 34, L['tray'])
    d = ImageDraw.Draw(tray)
    d.line((0, 0, 0, 33), rgb(L['bar'][3])); d.line((1, 0, 1, 33), shift(L['tray'][0], 0))
    put('TASKBARTRAY', tray)
    put('TASKBARTRAYVERTICAL', tray.transpose(Image.ROTATE_270))
    white, night = (255, 255, 255), rgb(L['bar'][3])
    teal_c = rgb(L['bean'])
    states = [glass(20, 26, 6, white, night, shift(L['bar'][0], .1), .16), glass(20, 26, 6, white, teal_c, teal_c, .34),
              glass(20, 26, 6, night, night, teal_c, .62), glass(20, 26, 6, white, night, white, .05),
              glass(20, 26, 6, night, rgb(L['caption'][1]), teal_c, .70), glass(20, 26, 6, teal_c, rgb(L['accent']), white, .45)]
    empty = Image.new('RGBA', (20, 26))
    empty.putpixel((0, 0), (0, 0, 0, 1))
    put('TASKBANDBUTTON', stack(states))
    put('TASKBANDBUTTONVERTICAL', stack(states))
    for n in ('TASKBANDBUTTONNOEDGE', 'TASKBANDBUTTONNOEDGEVERTICAL'):
        put(n, stack([empty] + states[1:3] + [empty] + states[4:]))
    put('TASKBANDFLASHBUTTON', glass(20, 26, 6, shift(L['bean_close'], .4), rgb(L['start'][3]), white, .95))
    put('TASKBANDFLASHBUTTONGROUPMENU', glass(20, 26, 6, shift(L['bean_close'], .4), rgb(L['start'][3]), white, .95))
    b = start_button(L)
    put('STARTBUTTON', b)
    b.save(out / 'NORMAL_STARTBUTTON.png')

    # menus, progress and the rest
    hot = gloss(46, 22, [L['accent_light'], '#34b3ac', L['accent'], '#17807d', L['accent'], '#126a68'])
    put('STARTGROUPTOOLBARBUTTON', stack([Image.new('RGB', (46, 22), RED), hot, hot]))
    bar = gloss(24, 18, [L['accent_light'], '#5fe0d0', '#2fbdb2', L['accent'], '#4fd6c8', '#126a68'])
    put('PROGRESSCHUNK', bar)
    put('PROGRESSCHUNKVERT', bar.transpose(Image.ROTATE_90))
    for n, c in (('NORMALGROUPHEAD', L['caption']), ('SPECIALGROUPHEAD', L['caption']),
                 ('STARTPANELLOGOFFBACKGROUND', L['caption']), ('STARTUSERPANEL', L['caption'])):
        put(n, gloss(32, 28, c))


def style_sheet(look, text):
    L = look
    ramps = L.get('style') != 'glass' and [(0, L['ink']), (.55, L['ink']), (.7, L['mid']), (.88, L['edge']), (.94, L['face']), (1, '#ffffff')]

    def recolor(m):
        name, vals = m.group(1), [int(v) for v in m.group(2).split()]
        low = name.strip().lower()
        if low == 'transparentcolor' or low.endswith('hint') or 'shadow' in low and vals == [0, 0, 0]:
            return m.group(0)
        g = sum(v * f for v, f in zip(vals, (.3, .59, .11))) / 255
        new = [int(round(np.interp(g, [s for s, _ in ramps], [rgb(c)[i] for _, c in ramps]))) for i in range(3)]
        return f'{name}= {new[0]} {new[1]} {new[2]}'
    if L.get('style') == 'glass':
        text = glass_look.style_sheet(L, text, 0)
    else:
        text = re.sub(r'(?m)^(\w*(?:color|color1|color2)\w* *)= *(\d+ \d+ \d+)', recolor, text, flags=re.I)

    def edit(section, **kv):
        nonlocal text
        a = text.index(f'\n[{section}]') + 1
        b = text.find('\n[', a)
        b = len(text) if b < 0 else b
        part = text[a:b].rstrip('\n')
        for k, v in kv.items():
            v = ' '.join(map(str, rgb(v))) if isinstance(v, str) and v.startswith('#') else v
            line = re.compile(rf'(?mi)^{k} *=.*$')
            part = line.sub(f'{k} = {v}', part) if line.search(part) else f'{part}\n{k} = {v}'
        text = text[:a] + part + '\n' + text[b:]

    if L.get('style') == 'glass':
        for section, values in glass_look.SHEET(L):
            edit(section, **values)
        return re.sub(r'(\[Window\.MaxCaption\][^\[]*?SizingType = stretch\n)SizingType = Tile\n', r'\1', text)

    edit('SysMetrics', ActiveCaption=L['caption'][3], GradientActiveCaption=L['caption'][1], CaptionText='#ffffff',
         InactiveCaption=L['caption_off'][3], GradientInactiveCaption=L['caption_off'][1], InactiveCaptionText=L['face'],
         Background=L['background'], Btnface=L['face'], BtnHighlight='#ffffff', BtnShadow=L['edge'], DkShadow3d=L['mid'],
         Light3d=L['face'], MenuBar=L['face'], Menu='#ffffff', MenuText=L['ink'], MenuHilight=L['highlight'],
         Highlight=L['highlight'], HighlightText='#ffffff', HotTracking='#5b2f9a', GrayText=L['mid'], Window='#ffffff')
    edit('Window.Caption', SizingMargins='10, 10, 10, 3', TransparentColor='255 0 255')
    edit('Window.Caption(Inactive)', TextColor=L['face'])
    edit('Window.MaxCaption', SizingMargins='4, 4, 4, 3')
    text = re.sub(r'(\[Window\.MaxCaption\][^\[]*?SizingType = stretch\n)SizingType = Tile\n', r'\1', text)
    edit('Window.MinCaption', SizingMargins='4, 4, 4, 3')
    edit('Window.SmallCaption', SizingMargins='7, 7, 7, 3', Transparent='true', TransparentColor='255 0 255')
    for s in ('ExplorerBar.NormalGroupHead', 'ExplorerBar.SpecialGroupHead'):
        edit(s, SizingMargins='3, 3, 3, 3', TextColor='#ffffff')
    edit('Start::Button', SizingType='Stretch', SizingMargins='36, 18, 0, 0', ContentMargins='5, 16, 7, 7',
         TextColor='#ffffff', TextShadowColor=L['start'][5], TextShadowOffset='1, 1', Font='Tahoma, 10, Bold')
    for s in ('TaskBand::Toolbar.Button', 'TaskBand::Toolbar.DropdownButton', 'TaskBar::Toolbar.Button',
              'TaskBar::Toolbar.DropdownButton', 'TaskBar::Rebar.Chevron', 'TaskBar::Rebar.ChevronVert',
              'TaskBandVert::Toolbar.Button', 'TaskBandVert::Toolbar.DropdownButton', 'TaskBarVert::Toolbar.Button',
              'TaskBarVert::Toolbar.DropdownButton', 'TaskBand.FlashButton', 'TaskBand.FlashButtonGroupMenu'):
        edit(s, SizingMargins='7, 7, 8, 8')
    edit('TrayNotifyHoriz::TrayNotify.Background', SizingMargins='3, 1, 3, 3', ContentMargins='12, 8, 0, 0')
    edit('TrayNotifyVert::TrayNotify.Background', SizingMargins='3, 3, 3, 1', ContentMargins='0, 0, 12, 8')
    for s in ('StartMenu::Toolbar(Hot)', 'StartMenu::MenuBand(Hot)'):
        edit(s, TextColor='#ffffff')
    return text


def main():
    look = LOOKS[sys.argv[1]]
    top = THEMES / look['folder']
    dest = top / f"{look['file']}.msstyles"
    for d in ('bitmaps', 'textfiles', 'lang'):
        (dest / d).mkdir(parents=True, exist_ok=True)
    (top / 'CMakeLists.txt').write_text(f"\nadd_subdirectory({look['file']}.msstyles)\n")
    cm = (SOURCE / 'CMakeLists.txt').read_text().replace('Lautus', look['folder']).replace('lautus', look['file'])
    (dest / 'CMakeLists.txt').write_text(cm)
    rc = (SOURCE / 'lautus.rc').read_text(encoding='utf-8', errors='surrogateescape')
    rc = rc.replace('"Lautus', f"\"{look['title']}").replace('lautus', look['file'])
    # one set of names in every language
    rc = re.sub(r'(?s)#ifdef LANGUAGE_.*', '', rc).rstrip() + '\n\n#include "lang/en-US.rc"\n'
    (dest / f"{look['file']}.rc").write_text(rc, encoding='utf-8', errors='surrogateescape')
    lang = (SOURCE / 'lang' / 'en-US.rc').read_text().replace('ENGLISH, SUBLANG_ENGLISH_US', 'NEUTRAL, SUBLANG_NEUTRAL')
    for n, s in ((1000, look['title']), (2000, f"PawOS {look['title']}"), (5000, look['title']), (5002, 'Rune Paw'),
                 (5003, 'Rune Paw, based on Lautus by Pisarz'), (5004, 'Released under GNU/GPL 2.0'),
                 (5005, 'https://github.com/Fett-Ohart/PawOS'), (5007, 'Visual Style for PawOS')):
        lang = re.sub(rf'{n}, ".*"', f'{n}, "{s}"', lang)
    (dest / 'lang' / 'en-US.rc').write_text(lang)
    for f in (SOURCE / 'textfiles').glob('*.INI'):
        t = f.read_bytes().decode('latin-1').replace('\r\n', '\n')
        (dest / 'textfiles' / f.name).write_text(style_sheet(look, t), encoding='latin-1')
    paint(look, dest / 'bitmaps')


main()
