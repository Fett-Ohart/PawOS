#!/usr/bin/env python3
"""Makes what the loader draws before the boot animation starts: the outline of the paw and a small font.

    python3 make_start.py      (pip install fonttools)

Writes boot/freeldr/freeldr/arch/uefi/uefipaw.h (the paw, same shape as everywhere) and start.ttf next to this
script: Nunito (SIL Open Font License, see ../fonts/Nunito-OFL.txt), cut down to the plain English characters.
boot/freeldr/freeldr/arch/uefi/uefipaint.c draws them, in any size.
"""
import math
from pathlib import Path
from fontTools import subset
from fontTools.ttLib import TTFont
from fontTools.varLib.instancer import instantiateVariableFont

HERE = Path(__file__).resolve().parent
# Same as in make_boot.py
TOES = [(-66, -20, 20, 29, -22), (-25, -60, 21.5, 31, -7), (25, -60, 21.5, 31, 7), (66, -20, 20, 29, 22)]
PAD = [(0, -14), (26, -14, 34, 8, 47, 22), (62, 40, 50, 67, 27, 66), (14, 66, 10, 62, 0, 62), (-10, 62, -14, 66, -27, 66),
       (-50, 67, -62, 40, -47, 22), (-34, 8, -26, -14, 0, -14)]


def paw():
    shapes = []
    for x, y, rx, ry, r in TOES:
        r = math.radians(r)
        shapes.append([(x + rx * math.cos(a) * math.cos(r) - ry * math.sin(a) * math.sin(r),
                        y + rx * math.cos(a) * math.sin(r) + ry * math.sin(a) * math.cos(r))
                       for a in (2 * math.pi * i / 48 for i in range(48))])
    pad, (x0, y0) = [], PAD[0]
    for x1, y1, x2, y2, x3, y3 in PAD[1:]:
        for i in range(12):
            u, v = i / 12, 1 - i / 12
            pad.append((v**3 * x0 + 3 * v * v * u * x1 + 3 * v * u * u * x2 + u**3 * x3,
                        v**3 * y0 + 3 * v * v * u * y1 + 3 * v * u * u * y2 + u**3 * y3))
        x0, y0 = x3, y3
    shapes.append(pad)
    left = min(x for s in shapes for x, y in s)
    top = min(y for s in shapes for x, y in s)
    shapes = [[(round((x - left) * 64), round((y - top) * 64)) for x, y in s] for s in shapes]
    out = ['/* Made by media/pawos/boot/make_start.py. 1/64 steps, from the top left corner. */', '',
           f'#define PAW_WIDTH   {max(x for s in shapes for x, y in s)}',
           f'#define PAW_HEIGHT  {max(y for s in shapes for x, y in s)}', '',
           'static const SHORT PawPoints[][2] =', '{']
    for s in shapes:
        for i in range(0, len(s), 8):
            out.append('    ' + ' '.join(f'{{{x}, {y}}},' for x, y in s[i:i + 8]))
    out += ['};', '', '/* How many points each toe has, and the pad */',
            'static const UCHAR PawShapes[] = {' + ', '.join(str(len(s)) for s in shapes) + '};', '']
    (HERE.parents[2] / 'boot/freeldr/freeldr/arch/uefi/uefipaw.h').write_text('\n'.join(out))


def font():
    f = instantiateVariableFont(TTFont(HERE.parent / 'fonts' / 'Nunito.ttf'), {'wght': 600})
    options = subset.Options(hinting=False, drop_tables=['GDEF', 'GPOS', 'GSUB', 'STAT', 'gasp'], layout_features=[], name_IDs=[0, 1, 2, 13, 14], notdef_outline=True)
    s = subset.Subsetter(options)
    s.populate(unicodes=range(0x20, 0x7F))
    s.subset(f)
    f.save(HERE / 'start.ttf')
    # The loader doesn't read the character table: glyph 1 has to be the space, 2 the !, and so on
    f = TTFont(HERE / 'start.ttf')
    want = [f.getBestCmap()[c] for c in range(0x20, 0x7F)]
    if f.getGlyphOrder()[1:96] != want:
        from fontTools.ttLib.reorderGlyphs import reorderGlyphs
        reorderGlyphs(f, ['.notdef'] + want + [g for g in f.getGlyphOrder()[1:] if g not in want])
        f.save(HERE / 'start.ttf')
    assert TTFont(HERE / 'start.ttf').getGlyphOrder()[1:96] == want


paw()
font()
