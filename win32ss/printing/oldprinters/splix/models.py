#!/usr/bin/env python3
"""Makes models.h out of SpliX's PPD files.

    python3 models.py splix-*/ppd/*.ppd splix-*/ml*.ppd > models.h
"""
import re, sys

kinds, models = {}, {}

def text(s):
    return 'NULL' if s is None else '"%s"' % s

for name in sorted(sys.argv[1:], key=lambda n: n.split('/')[-1]):
    if re.search('(fr|pt).ppd$', name):
        continue
    ppd = open(name, encoding='latin1').read()

    def get(key):
        m = re.search(r'^\*%s: *"?([^"\n]*)' % key, ppd, re.M)
        return m[1] if m else None

    color = get('ColorDevice') == 'True'
    duplex = '*OpenUI *Duplex' in ppd and get('QPDL ManualDuplex') is None     # Turning the paper by hand isn't there yet
    model = re.search(r'^\*ColorModel %s/.*cupsCompression (\d+)' % get('DefaultColorModel'), ppd, re.M)
    left, bottom = re.search(r'^\*ImageableArea A4[^"]*"([\d.]+) ([\d.]+)', ppd, re.M).groups()
    assert get('PJL BeginPJL') == '<1B>%-12345X' and get('PJL EndPJL') == '<09><1B>%-12345X' and get('QPDL BandSize') == '128'
    kind = '{ %d, %d, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %s, %sf, %sf }' % (
        color, duplex, 'BACK_ROTATED' if get('cupsFlipDuplex') == 'True' or get('cupsBackSide') == 'Rotated' else 'BACK_NORMAL',
        model[1], text(get('QPDL QPDLVersion')), text(get('QPDL PacketSize')), text(get('General DocHeaderValues')),
        text(get('QPDL ReverseDuplex') or get('ReverseDuplex')),
        text(get('DefaultEconoMode')), text(get('DefaultJamRecovery')), text(get('DefaultTonerDensity')), text(get('DefaultSRTMode')),
        text(get('DefaultAltitude')), float(left), float(bottom))
    models[get('ModelName')] = (get('Manufacturer'), kinds.setdefault(kind, len(kinds)))

print('/* Made by models.py from the PPD files of SpliX, (C) 2006-2008 Aurelien Croc, GPL version 2 */\n')
print('static const KIND Kinds[] =\n{')
for k in kinds:
    print('    %s,' % k)
print('};\n\nstatic const struct { const char *maker, *name; unsigned char kind; } Models[] =\n{')
for n, (maker, k) in models.items():
    print('    { "%s", "%s", %d },' % (maker, n, k))
print('};')
