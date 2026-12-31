#!/usr/bin/env python3
"""Cuts the two weights PawOS uses out of the variable Nunito font: python3 make_fonts.py  (pip install fonttools)."""
from fontTools.ttLib import TTFont
from fontTools.varLib.instancer import instantiateVariableFont

for weight, style, name in ((600, 'Regular', 'nunito'), (800, 'Bold', 'nunitobd')):
    f = instantiateVariableFont(TTFont('Nunito.ttf'), {'wght': weight})
    full = 'Nunito' if style == 'Regular' else 'Nunito Bold'
    f['name'].names = [n for n in f['name'].names if n.nameID in (0, 13, 14)]
    for i, s in ((1, 'Nunito'), (2, style), (3, full + ' PawOS'), (4, full), (5, 'Version 1.0'), (6, full.replace(' ', '-'))):
        f['name'].setName(s, i, 3, 1, 0x409)
    bold = style == 'Bold'
    f['OS/2'].usWeightClass = 700 if bold else 400
    f['OS/2'].fsSelection = f['OS/2'].fsSelection & ~0x61 | (0x20 if bold else 0x40)
    f['head'].macStyle = 1 if bold else 0
    f.save(f'{name}.ttf')
