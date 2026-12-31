#!/usr/bin/env python3
"""Makes the three fonts that let PawOS show every living script and emoji:

  notocjk.ttc    Chinese, Japanese, Korean (Noto Sans CJK Regular, without the "Mono" faces)
  pawworld.ttf   20 more scripts in one file (merged from the Noto Sans fonts)
  pawemoji.ttf   color emoji (Twemoji as a COLR/CPAL font)

Usage: make_world_fonts.py NotoSansCJK-Regular.ttc FOLDER_WITH_NotoSans*-Regular.ttf twemoji.woff2 OUTDIR
Needs: pip install fonttools brotli.   Where the sources come from and their licences: README.md
"""
import os
import sys

from fontTools import merge, subset
from fontTools.ttLib import TTCollection, TTFont

SCRIPTS = ['Devanagari', 'Arabic', 'Thai', 'Lao', 'Khmer', 'Myanmar', 'Bengali', 'Gurmukhi',
           'Gujarati', 'Oriya', 'Tamil', 'Telugu', 'Kannada', 'Malayalam', 'Sinhala', 'Ethiopic',
           'Armenian', 'Georgian', 'Hebrew', 'Cherokee', 'Thaana', 'Syriac']


def rename(font, family, version, extra=None):
    name = font['name']
    keep = {0, 13, 14}
    name.names = [n for n in name.names if n.nameID in keep and n.platformID == 3]
    texts = {1: family, 2: 'Regular', 3: family + ' ' + version, 4: family,
             5: 'Version ' + version, 6: family.replace(' ', '')}
    texts.update(extra or {})
    for i, t in texts.items():
        name.setName(t, i, 3, 1, 0x409)


def cjk(src, out):
    ttc = TTCollection(src)
    ttc.fonts = [f for f in ttc.fonts if 'Mono' not in f['name'].getDebugName(1)]
    for f in ttc.fonts:
        print('  ', f['name'].getDebugName(1))
        # PawOS draws these itself and needs no fancy variants: only what vertical text uses
        for tag in ('GPOS', 'VORG', 'BASE'):
            if tag in f:
                del f[tag]
    ttc.save(out, shareTables=True)


def world(folder, out, tmp):
    files = []
    for s in SCRIPTS:
        p = os.path.join(folder, 'NotoSans%s-Regular.ttf' % s)
        f = TTFont(p)
        assert f['head'].unitsPerEm == 1000, p
        o = subset.Options(layout_features=['*'], hinting=False, notdef_outline=True,
                           glyph_names=False, name_IDs=['*'], legacy_cmap=False)
        sub = subset.Subsetter(o)
        # Latin letters and digits are in every one of them; the fonts beside this one have those
        chars = [c for c in f.getBestCmap() if c >= 0x500 or c in (0x20, 0xA0)]
        sub.populate(unicodes=chars)
        sub.subset(f)
        q = os.path.join(tmp, s + '.ttf')
        f.save(q)
        files.append(q)
    m = merge.Merger().merge(files)
    m['OS/2'].usWinAscent, m['OS/2'].usWinDescent = 1069, 293
    m['hhea'].ascent, m['hhea'].descent = 1069, -293
    m['OS/2'].sTypoAscender, m['OS/2'].sTypoDescender = 1069, -293
    m['OS/2'].recalcUnicodeRanges(m)
    rename(m, 'Paw World', '1.0', {
        0: 'Copyright 2015-2020 Google LLC. All Rights Reserved. Merged for PawOS.',
        13: 'This Font Software is licensed under the SIL Open Font License, Version 1.1.',
        14: 'https://scripts.sil.org/OFL'})
    m.save(out)
    print('  ', len(m.getBestCmap()), 'characters')


def lighter_paw(f):
    """Dark brown paw prints can't be seen on a dark window, and PawOS likes to show its paws."""
    glyph = f.getBestCmap()[0x1F43E]
    palette = f['CPAL'].palettes[0]
    color = next(i for i, c in enumerate(palette) if (c.red, c.green, c.blue) == (0xC1, 0x69, 0x4F))
    for layer in f['COLR'].ColorLayers[glyph]:
        layer.colorID = color


def emoji(src, out):
    f = TTFont(src)
    f.flavor = None
    for tag in ('FFTM', 'fpgm', 'prep', 'cvt ', 'gasp'):  # drawn without hinting
        if tag in f:
            del f[tag]
    for g in f['glyf'].glyphs.values():
        g.removeHinting()
    f['OS/2'].recalcUnicodeRanges(f)
    lighter_paw(f)
    rename(f, 'Paw Emoji', '1.0', {
        0: 'Emoji art: Twemoji, Copyright 2020 Twitter, Inc and other contributors, CC BY 4.0. '
           'Font: Copyright 2016-2018 Mozilla Foundation, Apache License 2.0. Renamed for PawOS, paw prints in a lighter brown.',
        13: 'Emoji art CC BY 4.0, font code Apache License 2.0',
        14: 'https://creativecommons.org/licenses/by/4.0/'})
    f.save(out)
    print('  ', f['maxp'].numGlyphs, 'glyphs')


def main():
    cjk_src, folder, emoji_src, outdir = sys.argv[1:5]
    tmp = sys.argv[5] if len(sys.argv) > 5 else outdir
    what = sys.argv[6] if len(sys.argv) > 6 else 'cwe'
    if 'c' in what:
        cjk(cjk_src, os.path.join(outdir, 'notocjk.ttc'))
    if 'w' in what:
        world(folder, os.path.join(outdir, 'pawworld.ttf'), tmp)
    if 'e' in what:
        emoji(emoji_src, os.path.join(outdir, 'pawemoji.ttf'))


if __name__ == '__main__':
    main()
