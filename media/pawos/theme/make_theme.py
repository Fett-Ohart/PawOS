#!/usr/bin/env python3
"""Makes a PawOS visual style from the grey Lautus theme that comes with ReactOS.

    python3 make_theme.py midnight-rune      (or moon-glass, or any other name in LOOKS)
    python3 make_theme.py check              (is all text readable?)
    python3 make_theme.py all                (every look)

Each look is drawn once for every size in SIZES (125 % to 300 %). Those go into one pack per
size, art/<dpi>.bin; dll/win32/uxtheme/art.c reads them and says how they are built.

Lautus gives the layout. Every picture is recolored, and the parts that make up
the PawOS look (title bars, toe bean buttons, taskbar, Start button) are drawn
here from scratch. A new look only needs a new entry in LOOKS.

Needs Python 3 with Pillow and numpy.
"""
import re, shutil, struct, sys, zlib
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
    # The looks below: every color as in the drawings, where only what differs from Moon Glass is named (glass.py, DEFAULTS).
    # Light ones: text and accent need 4.5:1 on face and page; python3 make_theme.py check measures all of them.
    'sunny-hills': dict(
        folder='SunnyHills', file='sunnyhills', title='Sunny Hills', style='glass', font='Nunito', wallpaper='Sunny Hills',
        text='#12294a', sub='#3a5475', dim='#66809c', head='#0a55b4', teal='#0b5cbe',
        face='#e6f2fc', page='#ffffff', field='#ffffff', track='#d3e3f1', edge='#86aed4', rim='#1158b4',
        caption=['#4aa5fb', '#1f7ae8', '#1467d6'], caption_off=['#a9cdf0', '#8fbbe6'], title_text='#ffffff', title_text_off='#1c3f68',
        do=['#a4ec86', '#6fcf4e', '#4cb234'], do_text='#0d2a06', go=['#3f8a28', '#317a1c', '#256612'], close=['#ee6a4a', '#d63f22', '#b92f14'],
        pick='#bfe0ff', pick_text='#12294a', hot_text='#0a2c5c', tint='#5f9bd6', soft=.12, line=.75, thumb='#4d8fd0', thumb_mix=.55,
        bar=['#1f6bc8', '#1052ae'], bar_line='#7dc0ff', bar_fill=['#a4ec86', '#6fcf4e', '#4cb234'], background='#3f86d8',
        bar_on='#ffffff', bar_on_edge='#ffffff', bar_on_alpha=.14, mark='#b8f48e', flash_edge='#ffd9a8',
        plate_alpha=.20, plate_edge=.55, plate_off=.35, sign_off='#1c3f68', seam=False, r=9, dark3d='#5b86b4', desk3d='#a9c8e6', shadow='#7f9cba'),
    'clockwork-cabin': dict(
        folder='ClockworkCabin', file='clockworkcabin', title='Clockwork Cabin', style='glass', font='Nunito', wallpaper='Clockwork Cabin',
        text='#fdeed3', sub='#e3c9a0', dim='#a88a62', head='#f3c266', teal='#58ecd8',
        face='#3a2112', page='#2a170c', field='#1b0e07', track='#241208', edge='#8f6632', rim='#c8944a',
        caption=['#7a4a26', '#55301a', '#472613'], caption_off=['#4c2e1a', '#3f2514'], title_text='#fff0d0', title_text_off='#d9bd92',
        do=['#a8fff0', '#45dcc8', '#1fb8a6'], do_text='#06302b', go=['#f0c878', '#cf9843', '#a87428'], start_text='#2c1606',
        close=['#d4583a', '#b23c1d', '#8f2a10'], pick='#1b655c', tint='#e2aa54', soft=.18, line=.60, thumb='#e2aa54', thumb_mix=.45,
        bar=['#5f381d', '#331b0e'], bar_line='#c8944a', bar_fill=['#a8fff0', '#45dcc8', '#17b7a4'], background='#2a170c',
        bar_plate='#ffdf9c', bar_on='#d9a350', bar_on_edge='#f0c878', mark='#4fe6d2', flash_edge='#ffe0a0',
        plate=['#e9bd6c', '#b98431'], plate_alpha=1, plate_edge=.9, sign='#2c1606', plate_off=.45, sign_off='#fdeed3',
        r=6, rb=4, rs=8, seam=False, dark3d='#120803', desk3d='#1b0e07', shadow='#120803'),
    'deep-blue': dict(
        folder='DeepBlue', file='deepblue', title='Deep Blue', style='glass', font='Nunito', wallpaper='Deep Blue',
        text='#eefcff', sub='#b9e2f2', dim='#7aa9c4', head='#ffb3a2', teal='#7ff5e6',
        face='#0d3f6b', page='#082c54', field='#051d3d', track='#072648', edge='#3f86ab', rim='#6fc0d8',
        caption=['#1c78a6', '#125482'], caption_off=['#145580', '#0f466f'],
        do=['#c8fff7', '#7ff0e0', '#4fdccb'], do_text='#04303a', go=['#ff9d8a', '#ef7663', '#dd5c49'], start_text='#2a0906',
        close=['#d95a48', '#bb3f2f', '#9b2e20'], pick='#15697f', tint='#96e6fa', soft=.18, line=.50, thumb='#96e6fa', thumb_mix=.42,
        bar=['#0f5684', '#062a52'], bar_line='#4a9cc0', bar_fill=['#ffc0a8', '#ff9480', '#f47a66'], background='#062a52',
        bar_plate='#c0f2ff', bar_on='#5cc0e0', bar_on_edge='#b4f0ff', mark='#ff9d8a', flash_edge='#ffd0c4',
        r=13, rb=9, dark3d='#021026', desk3d='#051d3d', shadow='#021026'),
    'cassette-sunset': dict(
        folder='CassetteSunset', file='cassettesunset', title='Cassette Sunset', style='glass', font='Nunito', wallpaper='Cassette Sunset',
        text='#3a1b36', sub='#6e4354', dim='#957068', head='#a5302a', teal='#9c2a4e',
        face='#fbe9c6', page='#fffaf0', field='#fffcf2', track='#ecd2a4', edge='#c69a72', rim='#8a2f3c',
        caption=['#ffc65c', '#f59a4a', '#ee7f42'], caption_off=['#f3d9a8', '#e8c48e'], title_text='#2b0f22', title_text_off='#5a3440',
        do=['#ffdf90', '#fbbd5d', '#f0a040'], do_text='#2b0f22', go=['#ffcf70', '#f5a643', '#e4832c'], start_text='#3a1230',
        close=['#c2375c', '#a82a50', '#861c40'], pick='#ffd283', pick_text='#3a1b36', hot_text='#5a1230', tint='#c0703a', soft=.14, line=.65,
        thumb='#c0573a', thumb_mix=.55, bar=['#5e2650', '#3a1435'], bar_line='#f5b03f', bar_text='#fff0cf',
        bar_fill=['#f5b03f', '#e8693a', '#c23454'], background='#5e2650', bar_plate='#ffdc96', bar_on='#ffb95e', bar_on_edge='#ffdc96', bar_on_alpha=.24,
        mark='#ffc65c', flash_edge='#ffe0a0', plate=['#fff6df', '#f4d9a6'], plate_alpha=.95, plate_edge=.95, sign='#7a2540', plate_off=.7, sign_off='#7a2540',
        r=8, rb=5, rs=8, seam=False, dark3d='#a87858', desk3d='#e6cfa4', shadow='#a87858'),
    'rainy-window': dict(
        folder='RainyWindow', file='rainywindow', title='Rainy Window', style='glass', font='Nunito', wallpaper='Rainy Window',
        text='#f1f6fb', sub='#b9c9d8', dim='#8496a8', head='#ffc67a', teal='#ffc67a',
        face='#26364a', page='#1a2638', field='#111a28', track='#172231', edge='#566c84', rim='#7f97ae',
        caption=['#4a627c', '#324558'], caption_off=['#34475b', '#2b3b4f'],
        do=['#ffe0b0', '#ffbf6c', '#f0a040'], do_text='#2e1803', go=['#ffd08a', '#f5a545', '#e08c2c'], start_text='#2e1803',
        close=['#d4604a', '#b5412e', '#92301f'], pick='#7a4d16', tint='#c8def0', soft=.16, line=.45, thumb='#c8def0', thumb_mix=.36,
        bar=['#33475e', '#141f30'], bar_line='#6a829a', bar_fill=['#ffd595', '#f8b457', '#f0982f'], background='#141f30',
        bar_plate='#dcecfa', bar_on='#8fb0cc', bar_on_edge='#c8def0', mark='#ffb95e', flash_edge='#ffe6c0',
        r=9, rs=9, dark3d='#080d16', desk3d='#111a28', shadow='#080d16'),
    'copper-coat': dict(
        folder='CopperCoat', file='coppercoat', title='Copper Coat', style='glass', font='Nunito', wallpaper='Copper Coat',
        text='#3b1f14', sub='#6f4a37', dim='#93705c', head='#9c3c15', teal='#1c6a60',
        face='#faead4', page='#fffaf1', field='#fffdf7', track='#ecd3b8', edge='#c79a78', rim='#8a3d18',
        caption=['#cf7440', '#b0562a', '#9c4620'], caption_off=['#ecc9a8', '#dfb48e'], title_text='#ffffff', title_text_off='#5a2e18',
        do=['#a8e8dc', '#6fcabc', '#4fb0a2'], do_text='#07302a', go=['#29857a', '#21756a', '#185a50'], close=['#d4503a', '#b5301f', '#922214'],
        pick='#b0ddd2', pick_text='#3b1f14', hot_text='#0f4a42', tint='#b8743f', soft=.12, line=.65, thumb='#b0673a', thumb_mix=.55,
        bar=['#a04e22', '#7a3412'], bar_line='#eaa273', bar_fill=['#8adccd', '#4fb8a9', '#2f9184'], background='#8a3d18',
        bar_plate='#ffe2be', bar_on='#ffd9ac', bar_on_edge='#ffe2be', bar_on_alpha=.18, mark='#8ff0de', flash_edge='#c8fff2',
        plate='#fff0dc', plate_alpha=.22, plate_edge=.6, plate_off=.45, sign_off='#5a2e18', seam=False, r=9, dark3d='#a87a58', desk3d='#e2c6a6', shadow='#a87a58'),
    'fresh-tracks': dict(
        folder='FreshTracks', file='freshtracks', title='Fresh Tracks', style='glass', font='Nunito', wallpaper='Fresh Tracks',
        text='#14304c', sub='#44617d', dim='#6f8aa4', head='#b0460a', teal='#1766ad',
        face='#e9f3fb', page='#ffffff', field='#ffffff', track='#d6e5f1', edge='#9cbcd8', rim='#7fa6c8',
        caption=['#ffffff', '#dcebf8'], caption_off=['#f2f7fc', '#e6f0f8'], title_text='#14304c', title_text_off='#4a6782',
        do=['#ffd0a8', '#ffa866', '#fa8e40'], do_text='#331402', go=['#ffb884', '#ff9a56', '#f47c2c'], start_text='#331402',
        close=['#ea6a50', '#d0452e', '#b0321c'], pick='#ffd9ba', pick_text='#14304c', hot_text='#0c3a66', tint='#5f9bd0', soft=.10, line=.62,
        thumb='#5f9bd0', thumb_mix=.55, bar=['#f6fbff', '#cfe2f3'], bar_line='#ffffff', bar_text='#14304c', bar_fill=['#8cc8f8', '#5aaef0', '#2b80d0'],
        background='#8fbce0', bar_plate='#2a6aa8', bar_on='#4a94d8', bar_on_edge='#2a78c0', bar_on_alpha=.22, mark='#f0742a', flash_edge='#ff8a3d',
        plate='#2a6aa8', plate_alpha=.12, plate_edge=.45, sign='#1766ad', plate_off=.06, r=12, rb=8, dark3d='#7f9fba', desk3d='#b8d0e4', shadow='#9ab4ca'),
    # clear = real see-through glass; the caption and bar colors are its tint
    'sea-glass': dict(
        folder='SeaGlass', file='seaglass', title='Sea Glass', style='glass', font='Nunito', wallpaper='Sea Glass',
        clear=(.52, .62, .55, .83),
        text='#0b2f3a', sub='#3a5e69', dim='#668790', head='#0a6a70', teal='#0a6c78',
        face='#eaf6f6', page='#ffffff', field='#ffffff', track='#d3e8e8', edge='#93bfc3', rim='#2a7e88',
        caption=['#ffffff', '#c9f0ee', '#a6e0e0'], caption_off=['#f4fbfb', '#dcefef', '#cfe6e6'], title_text='#04222b', title_text_off='#24464f',
        do=['#a6f0dc', '#5fd3bb', '#38b8a0'], do_text='#04302a', go=['#1f8a94', '#14707b', '#0d5963'], close=['#ec7660', '#d24a35', '#b03322'],
        pick='#b5e8e6', pick_text='#0b2f3a', hot_text='#053a42', tint='#3f98a2', soft=.12, line=.70, thumb='#3f9aa4', thumb_mix=.55,
        bar=['#155461', '#083542'], bar_line='#bff4f0', bar_fill=['#a6f0dc', '#5fd3bb', '#2fa692'], background='#2f8f9a',
        bar_plate='#e4ffff', bar_on='#c4fbf4', bar_on_edge='#e4ffff', bar_on_alpha=.15, mark='#9ff5df', flash_edge='#ffd9a8',
        plate='#ffffff', plate_alpha=.45, plate_edge=.85, sign='#0b4a56', plate_off=.25, sign_off='#3a6670',
        seam=False, r=9, rb=6, dark3d='#6fa3a8', desk3d='#b4d6d8', shadow='#7fa9ae'),
}

SIZES = 120, 144, 168, 192, 216, 240, 288  # dots per inch, 96 = 100 %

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


def cells(ini):
    """How many pictures there are in each file: name -> (count, below each other?)"""
    out = {}
    for part in re.split(r'(?m)^\[', ini)[1:]:
        value = lambda k, d: (re.findall(rf'(?mi)^{k} *= *(.*?) *$', part) or [d])[-1]
        n, down = int(value('ImageCount', '1')), value('ImageLayout', 'horizontal').lower() == 'vertical'
        for f in re.findall(r'(?mi)^(?:Glyph|Stock)?ImageFile\d? *= *(.*?) *$', part):
            f = re.sub(r'[\\/.]', '_', f).upper()
            if n > 1 or f not in out:
                out[f] = n, down
    return out


def enlarge(im, f, n, down):
    """A picture nobody draws at this size: every cell by itself, and see-through stays see-through."""
    a = np.asarray(im)
    w, h = (im.width, im.height // n) if down else (im.width // n, im.height)
    W, H = int(w * f + .5), int(h * f + .5)
    parts = []
    for i in range(n):
        c = a[i * h:(i + 1) * h] if down else a[:, i * w:(i + 1) * w]
        rgb_ = c[..., :3]
        keys = [k for k in (MAGENTA, RED) if (rgb_ == k).all(-1).any()]
        solid = ~np.logical_or.reduce([(rgb_ == k).all(-1) for k in keys]) if keys else np.ones(c.shape[:2], bool)
        alpha = c[..., 3] if c.shape[-1] == 4 else solid * np.uint8(255)
        big = Image.fromarray(np.dstack([rgb_, alpha]), 'RGBA').convert('RGBa').resize((W, H), Image.BICUBIC).convert('RGBA')
        big = np.asarray(big).copy()
        if c.shape[-1] == 3:
            hole = big[..., 3] < 128
            big = big[..., :3]
            if keys:
                big[hole] = keys[0]
        parts.append(big)
    return Image.fromarray(np.concatenate(parts, 0 if down else 1), im.mode)


def packs(look, dest):
    """art/<dpi>.bin for every size. The pictures for 100 % must be there already."""
    plain = dest / 'bitmaps'
    count = cells((dest / 'textfiles' / 'NormalNormal.INI').read_bytes().decode('latin-1').replace('\r\n', '\n'))
    names = re.findall(r'(?mi)^(\w+_BMP)\s+BITMAP\s.*?"bitmaps/(.*?)"', next(dest.glob('*.rc')).read_text(encoding='utf-8', errors='replace'))
    (dest / 'art').mkdir(exist_ok=True)
    for dpi in SIZES:
        f, drawn = dpi / 96, {}
        if look.get('style') == 'glass':
            glass_look.F = f
            glass_look.paint(look, plain, lambda p, im: drawn.__setitem__(p.name, im), load)
            glass_look.F = 1
        table, data, at = b'', b'', 8 + struct.calcsize('<52sHHIII') * len(names)
        for name, file in names:
            im = drawn.get(file)
            if im is None:
                im = enlarge(load(plain / file), f, *count.get(name.upper(), (1, True)))
            a = np.asarray(im)[::-1]
            a = a[..., [2, 1, 0, 3]] if im.mode == 'RGBA' else a[..., [2, 1, 0]]
            d = a.copy()
            d[1:] = a[1:] - a[:-1]
            z = zlib.compress(d.tobytes(), 9)
            table += struct.pack('<52sHHIII', name.encode(), im.width, im.height, a.shape[-1], at + len(data), len(z))
            data += z
        assert len(table) + 8 == at, 'the places in the table are wrong'
        (dest / 'art' / f'{dpi}.bin').write_bytes(struct.pack('<4sHH', b'PART', dpi, len(names)) + table + data)


def style_sheet(look, text, size='NormalNormal'):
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
        text = glass_look.style_sheet(L, text)
    else:
        text = re.sub(r'(?m)^(\w*(?:color|color1|color2)\w* *)= *(\d+ \d+ \d+)', recolor, text, flags=re.I)

    def edit(section, **kv):
        nonlocal text
        if f'\n[{section}]' not in text:
            text = text.replace('\n[Listbox]', f'\n[{section}]\n\n[Listbox]', 1)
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
        text = re.sub(r'(\[Window\.MaxCaption\][^\[]*?SizingType = stretch\n)SizingType = Tile\n', r'\1', text)
        return glass_look.bigger(text, {'NormalNormal': 1, 'LargeFontsNormal': 1.25, 'ExtraLargeNormal': 1.5}[size])

    edit('SysMetrics', ActiveCaption=L['caption'][3], GradientActiveCaption=L['caption'][1], CaptionText='#ffffff',
         InactiveCaption=L['caption_off'][3], GradientInactiveCaption=L['caption_off'][1], InactiveCaptionText=L['face'],
         Background=L['background'], Btnface=L['face'], BtnHighlight='#ffffff', BtnShadow=L['edge'], DkShadow3d=L['mid'],
         Light3d=L['face'], MenuBar=L['face'], Menu='#ffffff', MenuText=L['ink'], MenuHilight=L['highlight'],
         Highlight=L['highlight'], HighlightText='#ffffff', HotTracking='#5b2f9a', GrayText=L['mid'], Window='#ffffff')
    edit('Window.Caption', SizingMargins='10, 10, 10, 3', TransparentColor='255 0 255')
    edit('Window.Caption(Inactive)', TextColor=L['face'])
    edit('Window.CloseButton', FillColorHint=L['bean_close'])  # the Start menu's power button follows it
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


def check():
    """Reads every pair of letters and background a look uses, and names those under 4.5:1 (3:1 for switched-off text)."""
    def light(c):
        v = [x / 255 / 12.92 if x <= 10 else ((x / 255 + .055) / 1.055) ** 2.4 for x in (rgb(c) if isinstance(c, str) else c)]
        return .2126 * v[0] + .7152 * v[1] + .0722 * v[2]

    def ratio(a, b):
        a, b = sorted((light(a), light(b)))
        return (b + .05) / (a + .05)
    mix = glass_look.mix
    for name, look in LOOKS.items():
        if look.get('style') != 'glass':
            continue
        L = glass_look.full(look)
        soft, bad = mix(L['face'], L['tint'], L['soft']), []
        pairs = [('text on ' + b, L['text'], L[b], 4.5) for b in ('face', 'page', 'field')]
        pairs += [(f'{t} on {b}', L[t], L[b], 4.5) for t in ('sub', 'teal') for b in ('face', 'page')]
        pairs += [('dim on face', L['dim'], L['face'], 3), ('dim on page', L['dim'], L['page'], 3), ('head on face', L['head'], L['face'], 4.5),
                  ('button', L['text'], soft, 4.5), ('hot button', L['hot_text'], mix(soft, L['teal'], .22), 4.5),
                  ('hot menu line', L['hot_text'], mix(L['page'], L['teal'], .30), 4.5), ('picked', L['pick_text'], L['pick'], 4.5),
                  ('main button', L['do_text'], L['do'][2], 4.5), ('Start', L['start_text'], L['go'][0], 4.0), ('Start low', L['start_text'], L['go'][2], 4.0),
                  ('close sign', '#ffffff', L['close'][1], 4)]
        # real glass: the worst wallpaper is a black one behind dark letters and a white one behind light letters
        behind = lambda ink, c, solid: [mix('#000000' if light(ink) < .2 else '#ffffff', c, solid)] if L['clear'] else [c]
        on_, off_, _, bar_ = L['clear'] or (1, 1, 1, 1)
        glow = lambda c: [mix(x, '#ffffff', .45 if L['clear'] else 0) for x in c]  # nonclient.c puts a soft light behind the title
        pairs += [('title', L['title_text'], b, 4) for c in L['caption'][1:] for b in glow(behind(L['title_text'], c, on_))]
        pairs += [('title off', L['title_text_off'], b, 4.5) for c in L['caption_off'] for b in glow(behind(L['title_text_off'], c, off_))]
        pairs += [('taskbar', L['bar_text'], mix(b, L['bar_on'], L['bar_on_alpha']), 4) for c in L['bar'] for b in behind(L['bar_text'], c, bar_)]
        bad = [f'{n} {ratio(a, b):.1f}' for n, a, b, need in pairs if ratio(a, b) < need]
        print(f'{name}:', ', '.join(bad) or 'all fine')


def main():
    if sys.argv[1] == 'check':
        return check()
    for name in LOOKS if sys.argv[1] == 'all' else sys.argv[1:]:
        make(LOOKS[name])


def make(look):
    top = THEMES / look['folder']
    dest = top / f"{look['file']}.msstyles"
    for d in ('bitmaps', 'textfiles', 'lang', 'art'):
        (dest / d).mkdir(parents=True, exist_ok=True)
    (top / 'CMakeLists.txt').write_text(f"\nadd_subdirectory({look['file']}.msstyles)\n")
    cm = (SOURCE / 'CMakeLists.txt').read_text().replace('Lautus', look['folder']).replace('lautus', look['file'])
    cm = cm.replace('if(DLL_EXPORT_VERSION GREATER_EQUAL 0x600)\n    add_definitions(-DUSE_PNG_IMAGES)\nendif()',
                    '# This theme only has .bmp pictures, so USE_PNG_IMAGES stays off')
    cm = cm.replace('PROPERTIES OBJECT_DEPENDS "${_converted_files}")', 'PROPERTIES OBJECT_DEPENDS "${_converted_files};${ART}")')
    cm = cm.replace('\nset_source_files_properties(', '\n# the pictures for 125 % and more, see dll/win32/uxtheme/art.c\n'
                    'file(GLOB ART ${CMAKE_CURRENT_SOURCE_DIR}/art/*.bin)\nset_source_files_properties(', 1)
    (dest / 'CMakeLists.txt').write_text(cm)
    rc = (SOURCE / 'lautus.rc').read_text(encoding='utf-8', errors='surrogateescape')
    rc = rc.replace('"Lautus', f"\"{look['title']}").replace('lautus', look['file'])
    # one set of names in every language
    rc = re.sub(r'(?s)#ifdef LANGUAGE_.*', '', rc).rstrip()
    rc += '\n\n/* the same pictures for 125 % and more, see dll/win32/uxtheme/art.c */\n'
    rc += ''.join(f'ART{d} PAWART "art/{d}.bin"\n' for d in SIZES) + '\n#include "lang/en-US.rc"\n'
    (dest / f"{look['file']}.rc").write_text(rc, encoding='utf-8', errors='surrogateescape')
    lang = (SOURCE / 'lang' / 'en-US.rc').read_text().replace('ENGLISH, SUBLANG_ENGLISH_US', 'NEUTRAL, SUBLANG_NEUTRAL')
    for n, s in ((1000, look['title']), (2000, f"PawOS {look['title']}"), (5000, look['title']), (5002, 'Rune Paw'),
                 (5003, 'Rune Paw, based on Lautus by Pisarz'), (5004, 'Released under GNU/GPL 2.0'),
                 (5005, 'https://github.com/Fett-Ohart/PawOS'), (5007, 'Visual Style for PawOS')):
        lang = re.sub(rf'{n}, ".*"', f'{n}, "{s}"', lang)
    (dest / 'lang' / 'en-US.rc').write_text(lang)
    for f in (SOURCE / 'textfiles').glob('*.INI'):
        # the glass looks make their bigger letters themselves, all from the normal ones
        source = f.with_name('NormalNormal.INI') if look.get('style') == 'glass' else f
        t = source.read_bytes().decode('latin-1').replace('\r\n', '\n')
        (dest / 'textfiles' / f.name).write_text(style_sheet(look, t, f.stem), encoding='latin-1')
    paint(look, dest / 'bitmaps')
    packs(look, dest)


if __name__ == '__main__':
    main()
