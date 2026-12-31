#!/usr/bin/env python3
"""Make emoji.txt, the list behind the emoji panel.

Usage: make_list.py EMOJIBASE_DATA/en/data.json pawemoji.ttf emoji.txt

data.json is from the npm package emojibase-data (MIT), which takes names and search words from
Unicode's CLDR. Emoji that the font can't draw are left out. Needs fontTools.
"""
import json
import sys

from fontTools.ttLib import TTFont


def main():
    data = json.load(open(sys.argv[1], encoding='utf-8'))
    font = TTFont(sys.argv[2])
    cmap = font.getBestCmap()
    ligatures = {}
    for lookup in font['GSUB'].table.LookupList.Lookup:
        for table in lookup.SubTable:
            table = getattr(table, 'ExtSubTable', table)
            for first, items in getattr(table, 'ligatures', {}).items():
                for item in items:
                    ligatures.setdefault(first, set()).add(tuple(item.Component))

    def drawable(text):
        codes = [ord(c) for c in text]
        for skip in ((), (0xFE0F,)):
            glyphs = [cmap.get(c) for c in codes if c not in skip]
            if None in glyphs or not glyphs:
                continue
            if len(glyphs) == 1 or tuple(glyphs[1:]) in ligatures.get(glyphs[0], ()):
                return True
        return False

    lines, missing = [], []
    for e in sorted((e for e in data if 'group' in e and e['group'] != 2), key=lambda e: e['order']):
        if not drawable(e['emoji']):
            missing.append(e['label'])
            continue
        tone = next((s['emoji'] for s in e.get('skins', []) if s.get('tone') == 1), '')
        if tone and not drawable(tone):
            tone = ''
        group = e['group'] - (1 if e['group'] > 2 else 0)
        label = e['label'].replace('\u201c', '').replace('\u201d', '').replace('\u2019', "'")
        lines.append('\t'.join([str(group), e['emoji'], tone, label, ' '.join(e.get('tags', []))]))
    with open(sys.argv[3], 'w', encoding='utf-16-le', newline='') as out:
        out.write('\n'.join(lines) + '\n')
    print(len(lines), 'emoji,', len(missing), 'not in the font:', ', '.join(missing[:20]))


main()
