#!/usr/bin/env python3
# make.py OUT.ttf : draws "PawOS Icons", the window buttons that programs with their own title bar
# (Firefox, for one) take from a font. Needs fontTools. Our own drawing, free for any use (CC0).
# The signs sit where programs look for them; hivesft.inf points the names they ask for to this font.
import sys
from fontTools.fontBuilder import FontBuilder
from fontTools.pens.ttGlyphPen import TTGlyphPen
U = 2000; T = U // 10          # drawn for 10 pixels: every line is one pixel

def shape(*polygons):
    p = TTGlyphPen(None)
    for poly in polygons:
        p.moveTo(poly[0])
        for q in poly[1:]: p.lineTo(q)
        p.closePath()
    return p.glyph()

def box(x0, y0, x1, y1, hole=False):
    return [(x0, y0), (x1, y0), (x1, y1), (x0, y1)] if hole else [(x0, y0), (x0, y1), (x1, y1), (x1, y0)]

D = int(T * 0.72)              # the cross's arms, a little wider than a line so they look as strong
cross = [(0, D), (U//2 - D, U//2), (0, U - D), (D, U), (U//2, U//2 + D), (U - D, U),
         (U, U - D), (U//2 + D, U//2), (U, D), (U - D, 0), (U//2, U//2 - D), (D, 0)]
G = {
    'close':    shape(cross),
    'minimize': shape(box(0, 5*T, U, 6*T)),
    'maximize': shape(box(0, 0, U, U), box(T, T, U - T, U - T, True)),
    'restore':  shape(box(0, 0, 8*T, 8*T), box(T, T, 7*T, 7*T, True),
                      [(2*T, 9*T), (2*T, U), (U, U), (U, 2*T), (9*T, 2*T), (9*T, 9*T)]),
    '.notdef':  shape(),
    'space':    shape(),
}
order = ['.notdef', 'space', 'close', 'minimize', 'maximize', 'restore']
f = FontBuilder(U, isTTF=True)
f.setupGlyphOrder(order)
f.setupCharacterMap({0x20: 'space', 0xE8BB: 'close', 0xE711: 'close', 0xE921: 'minimize',
                     0xE922: 'maximize', 0xE923: 'restore'})
f.setupGlyf(G)
f.setupHorizontalMetrics({n: (U, 0) for n in order})
f.setupHorizontalHeader(ascent=U, descent=0)
f.setupNameTable({'copyright': 'Rune Paw Games, CC0 1.0', 'familyName': 'PawOS Icons', 'styleName': 'Regular',
                  'uniqueFontIdentifier': 'PawOS Icons 1', 'fullName': 'PawOS Icons', 'psName': 'PawOSIcons', 'version': 'Version 1.0'})
f.setupOS2(sTypoAscender=U, sTypoDescender=0, usWinAscent=U, usWinDescent=0)
f.setupPost()
f.save(sys.argv[1])
