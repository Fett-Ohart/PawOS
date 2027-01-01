#!/usr/bin/env python3
"""Makes models.h out of HPLIP's list of printers.

    sed 's/@[A-Z_]*@/x/g' hplip-*/prnt/drv/hpcups.drv.in > hpcups.drv
    ppdc -d ppd hpcups.drv
    python3 models.py ppd > models.h
"""
import glob, re, sys

# These need HP's closed plugin, or a library that isn't there
LEFT_OUT = ('hbpl1', 'ljzjstream', 'ljzxstream', 'quickconnect', 'ljjetready')

papers, classes, models = {}, {}, {}

def text(s):
    return '"%s"' % s.replace('\\', '\\\\').replace('"', '\\"')

def values(code):
    """<</cupsRowStep 0/HWResolution[600 600]>> as a dictionary"""
    found = {}
    for key, value in re.findall(r'/(\w+)\s*(\[[^\]]*\]|\([^)]*\)|[-\d.]+)', code):
        found[key] = value.strip('[]()')
    return found

for name in sorted(glob.glob(sys.argv[1] + '/*.ppd')):
    ppd = open(name, encoding='latin1').read()

    def get(key, default=''):
        m = re.search(r'^\*%s: *"?([^"\n]*)' % key, ppd, re.M)
        return m[1] if m else default

    def choices(option):
        return {c: values(code) for c, code in re.findall(r'^\*%s ([^/:\s]+)[^":]*: *"(.*)"' % option, ppd, re.M)}

    language = get('hpPrinterLanguage')
    if language in LEFT_OUT or 'proprietary plugin' in get('NickName'):
        continue

    # Paper: name, HP's number, points
    sizes = choices('PageSize')
    reach = dict(re.findall(r'^\*ImageableArea ([^/:\s]+)[^":]*: *"(.*)"', ppd, re.M))
    whole = dict(re.findall(r'^\*PaperDimension ([^/:\s]+)[^":]*: *"(.*)"', ppd, re.M))
    rows, seen = [], set()
    for size, code in sizes.items():
        base, _, kind = size.partition('.')
        if kind not in ('', 'Duplex') or re.search('CDDVD|Photo.*(TearOff|Tab)|(?i:Custom)|CardA4|CardLetter|ISO_AND_JIS_A4', base):
            continue
        w, h = map(float, whole[size].split())
        if (round(w), round(h), kind) in seen:
            continue            # Cards and the like, the plain one comes first
        seen.add((round(w), round(h), kind))
        l, b, r, t = map(float, reach[size].split())
        rows.append('{ %s, %g, %g, %g, %g, %g, %g, %d }' %
                    (code.get('cupsInteger0', '101'), w, h, l, h - t, w - r, b, kind == 'Duplex'))
    rows = tuple(rows)
    paper = papers.setdefault(rows, len(papers))

    modes, colors = choices('OutputMode'), choices('ColorModel')
    default = get('DefaultOutputMode')
    if default in ('Auto', 'Photo'):
        default = 'Normal'
    if language == 'ljcolor':
        default = 'Best'        # 600 dots per inch instead of 300, at no price for a laser printer
    color = dict(modes[default])
    color.update(colors.get(get('DefaultColorModel'), {}))
    gray = dict(modes.get('NormalGray') or modes.get('NormaGrayl') or modes[default])
    gray.update(colors.get('KGray') or colors.get('Gray') or colors.get(get('DefaultColorModel'), {}))
    media = choices('MediaType')[get('DefaultMediaType')]
    slots = choices('InputSlot')
    slot = slots[get('DefaultInputSlot')].get('MediaPosition', '7') if slots else '0'
    cartridge = choices('InstalledCartridge').get(get('DefaultInstalledCartridge'), {})

    def setting(s):
        x, y = s['HWResolution'].split()
        return '{ %s, %s, %s, %s, %s, %s, %s }' % (x, y, s['cupsColorSpace'], s['cupsRowStep'], s.get('OutputType', '0'),
                                                   s.get('cupsInteger2', '0'), text(s.get('cupsString0', '')))

    back = {'Rotated': 'BACK_ROTATED', 'Flipped': 'BACK_FLIPPED', 'ManualTumble': 'BACK_TUMBLE'}.get(
        get('cupsBackSide'), 'BACK_ROTATED' if get('cupsFlipDuplex') == 'True' else 'BACK_NORMAL')
    row = '{ %s, %s, %s, %s, %s, %s, %s, %d, %d, %s, %s, %s, %s, %d,\n      %s,\n      %s }' % (
        text(language), text(get('hpPrinterPlatform')), get('HPMechOffset', '0'), get('HPMechOffsetBSize', '0'),
        get('HPSPDClass', '0'), get('HPXOverSpray', '120'), get('HPYOverSpray', '60'),
        '*OpenUI *Duplex' in ppd, get('cupsEvenDuplex') == 'True', back,
        media.get('cupsMediaType', '0'), media.get('cupsInteger6', '0'), slot, paper,
        setting(color), setting(gray)) 
    row = row.replace(' },\n      { ', ' },\n      { ')
    kind = classes.setdefault((row, cartridge.get('cupsInteger1', '0')), len(classes))
    if len(sys.argv) > 2 and kind == len(classes) - 1 and kind not in models.values():
        print(kind, name, get('ModelName'), sep='\t', file=open(sys.argv[2], 'a'))     # For comparing with hpcups itself
    models[get('ModelName'), get('1284DeviceID')] = kind

print('/* Made by models.py from the hpcups.drv of HPLIP. Copyright HP Development Company, L.P., see the license in src/ */\n')
print('static const PAPER Papers[] =\n{')
starts = []
at = 0
for rows in papers:
    starts.append((at, len(rows)))
    at += len(rows)
    for r in rows:
        print('    %s,' % r)
print('};\n\nstatic const struct { unsigned short first, count; } PaperLists[] =\n{')
for s in starts:
    print('    { %d, %d },' % s)
print('};\n\nstatic const KIND Kinds[] =\n{')
for (row, cartridge) in classes:
    print('    %s,' % (row[:-2] + ', %s }' % cartridge))
print('};\n\nstatic const struct { const char *name, *id; unsigned short kind; } Models[] =\n{')
for (n, i), k in models.items():
    print('    { %s, %s, %d },' % (text(n if n.startswith('HP ') else 'HP ' + n), text(re.sub('DES:[^;]*;', '', i)), k))
print('};')
