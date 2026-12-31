#!/usr/bin/env python3
"""Makes models.h out of foo2zjs' PPD files and its shell scripts, which know the options for its programs.

    make foo2zjs-wrapper foo2hp2600-wrapper ... (in the foo2zjs folder)
    python3 models.py foo2zjs-folder > models.h

Every script runs for every paper with stand-ins that only write down what they are asked to do.
"""
import glob, os, re, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor

folder = os.path.abspath(sys.argv[1])
programs = 'zjs hp xqx lava qpdl slx hiperc oak ddst hbpl2'.split()
papers = { 'Letter': (612, 792), 'A4': (595, 842), 'Legal': (612, 1008), 'Executive': (522, 756), 'A5': (420, 595), 'A6': (297, 420),
           'B5': (516, 729), 'Env10': (297, 684), 'EnvDL': (312, 624), 'EnvC5': (459, 649), 'EnvMonarch': (279, 540) }
left_out = ('Generic', 'Kyocera', 'Oki C810')       # Not a printer, and those that want their pages lying on their side
firmware = {'1000': '1000', '1005': '1005', '1018': '1018', '1020': '1020', 'P1005': 'P1005', 'P1006': 'P1006',
            'P1007': 'P1005', 'P1008': 'P1006', 'P1505': 'P1505'}

bin = tempfile.mkdtemp()
def program(name, text):
    with open(os.path.join(bin, name), 'w') as f:
        f.write('#!/bin/sh\n' + text)
    os.chmod(os.path.join(bin, name), 0o755)
for p in programs:
    program('foo2' + p, 'printf "%s\\n" ' + p + ' "$@" > "$RECORD"\n')
for p in 'gs foo2zjs-pstops foo2zjs-icc2ps logger'.split():
    program(p, '[ "$1" = --version ] && echo 9.55\nexit 0\n')

def run(command):
    with tempfile.TemporaryDirectory() as d:
        subprocess.run(['sh', '%s/%s' % (folder, command[0])] + command[1:], cwd=folder, stdin=subprocess.DEVNULL,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                       env=dict(os.environ, PATH=bin + ':' + os.environ['PATH'], RECORD=d + '/r'))
        return open(d + '/r').read().split('\n')[:-1]

def answers(command):
    """What the program was told: the paper's part and the rest"""
    words, rest, own = run(command), [], {}
    i = 1
    while i < len(words):
        w = words[i]
        if w[:2] in ('-J', '-U', '-D', '-n', '-d'):
            i += (w in ('-J', '-U')) and i + 1 < len(words) and words[i + 1][:1] != '-'
        elif w[:2] in ('-g', '-p'):
            own[w[1]] = w[2:]
        elif w in ('-u', '-l'):
            i += 1
            own[w[1]] = words[i]
        elif w == '-L':
            i += 1
            rest.append('-L' + words[i])
        elif w[:2] == '-r':
            own['r'] = w[2:]
            rest.append(w)
        elif w in ('-A', '-B'):
            pass            # Takes colors away under black. DitherColorRow() has black taken care of
        elif w:
            rest.append(w)
        i += 1
    return words[0], rest, own

def look(name):
    ppd = open(name, encoding='latin1').read()
    model = re.search(r'^\*ModelName: *"([^"]*)', ppd, re.M)[1]
    if model.startswith(left_out):
        return None
    base = re.search(r'^\*FoomaticRIPCommandLine: *"([^%"&]*)', ppd, re.M)[1].split()
    options = {}
    for key, value, text in re.findall(r'^\*FoomaticRIPOptionSetting (\w+)=(\S+): *"([^"]*)"', ppd, re.M):
        options.setdefault(key, {})[value] = text.replace('&&', '').split()

    if 'PrinterType' in options:
        types = options['PrinterType']
        base += types.get('BW') or types.get('Color') or list(types.values())[0]
    resolutions = options.get('Resolution', {})
    base += resolutions.get('600x600dpi') or resolutions.get('1200x600dpi') or []
    colors = options.get('ColorMode', {})
    color = 'Color' in colors or 'ICM' in colors
    duplex = 'DuplexNoTumble' in options.get('Duplex', {})

    sizes, gray = [], None
    for paper in papers:
        if paper not in options['PageSize']:
            continue
        p, gray, own = answers(base + options['PageSize'][paper])
        sizes.append((paper, own))
    colored = answers(base + ['-c'] + options['PageSize']['A4'])[1] if color else None
    ids = re.search(r'^\*1284DeviceID: *"([^"]*)', ppd, re.M)
    maker = os.path.basename(name).split('-')[0].replace('_', ' ')
    own = re.search(r'(?:MDL|MODEL):([^;]*)', ids[1]) if ids else None
    return model, maker, own and own[1], p, gray, colored, duplex, sizes

with ThreadPoolExecutor(8) as pool:
    found = [f for f in pool.map(look, sorted(glob.glob(folder + '/PPD/*.ppd'))) if f]

sizesets, kinds, models = {}, {}, []
for model, maker, own, p, gray, colored, duplex, sizes in found:
    rows = []
    for paper, o in sizes:
        x, y = map(int, o['g'].split('x'))
        rx, ry = map(int, o['r'].split('x'))
        if abs(x / rx * 72 - papers[paper][0]) > 9 or abs(y / ry * 72 - papers[paper][1]) > 9:
            print('%s: %s left out, %s dots' % (model, paper, o['g']), file=sys.stderr)    # Goes in sideways
            continue
        rows.append('{ "%s", "%s", %d, %d, "%s", "%s" }' % (paper, o['p'], x, y, o.get('u', '0'), o.get('l', '0')))
    assert ry == 600 and rx in (600, 1200), (model, o)
    s = sizesets.setdefault(tuple(rows), len(sizesets))
    kind = '{ %s, %d, %d, Papers%d, sizeof(Papers%d) / sizeof(Papers%d[0]), "%s", %s }' % (
        'Foo2' + p, duplex, rx // ry, s, s, s, ' '.join(gray), '"%s"' % ' '.join(colored) if colored else 'NULL')
    k = kinds.setdefault(kind, len(kinds))
    fw = next(('"sihp%s.dl"' % v for n, v in firmware.items() if re.fullmatch('HP LaserJet ' + n, model)), 'NULL')
    models.append((maker, model, k, fw))
    if own and own.strip().lower() not in model.lower():
        models.append((maker, own.strip(), k, fw))

print('/* Made by models.py from the PPD files and scripts of foo2zjs, (C) 2003-2014 Rick Richardson, GPL version 2 or later */\n')
for rows, n in sizesets.items():
    print('static const PAPER Papers%d[] =\n{\n%s\n};\n' % (n, '\n'.join('    %s,' % r for r in rows)))
print('static const KIND Kinds[] =\n{')
for k in kinds:
    print('    %s,' % k)
print('};\n\nstatic const struct { const char *maker, *name; unsigned char kind; const char *firmware; } Models[] =\n{')
for maker, n, k, fw in models:
    print('    { "%s", "%s", %d, %s },' % (maker, n, k, fw))
print('};')
