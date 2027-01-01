#!/usr/bin/env python3
"""Makes base/applications/pawextra/extras.lst: downloads each package once, looks inside, writes down the fingerprints.

  make_list.py --wifi FOLDER   makes wifi.lst from wifi-files.txt and wifi-cards.txt in FOLDER, which
                               drivers/graft/tools/wifi-firmware.py writes. Downloads nothing.
  make_list.py [FOLDER]    FOLDER keeps the packages, so a second run needs no internet. Needs the program zstd.

Nothing that this downloads belongs into the repository, onto a disc or into a release.
"""
import bz2, hashlib, io, json, os, subprocess, sys, tarfile, tempfile, urllib.request

MSYS = 'https://mirror.msys2.org/mingw/'
# part, name in "PawOS Extras", address, name inside the package ("*": one packed file), licence
FILES = [
    ('video', 'openh264.dll', 'http://ciscobinary.openh264.org/openh264-2.7.0-win64.dll.bz2', '*',
     "Cisco's binary licence, see below"),
    ('video', 'dav1d.dll', MSYS + 'mingw64/mingw-w64-x86_64-dav1d-1.6.0-1-any.pkg.tar.zst', 'mingw64/bin/libdav1d-7.dll',
     'BSD-2-Clause'),
]
# Pictures: what the libraries need comes first, because programs only look whether the last one is there
PICTURES = json.load(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'pictures.json')))
FILES += [('pictures', f['target'], f['package'], f['path_in_package'], f['license'])
          for f in sorted(PICTURES, key=lambda f: ('libde265' in f['target'], f['target'])) if f['target'] != 'dav1d.dll']
# Known from base/applications/pawmedia/programs/cisco.cpp: Cisco's server can't be reached from everywhere
CISCO = ('openh264-2.7.0-win64.dll.bz2', '0ef5e7f3b38753b15c13afa0418d4d7805fa228e6adfd3e425bbf758cff1c288')

here = os.path.dirname(os.path.abspath(__file__))
lists = os.path.join(here, '../../../base/applications/pawextra/')

if sys.argv[1:2] == ['--wifi']:
    out, address, cards = ['# Made by media/pawos/extras/make_list.py --wifi. What the columns are: list.c'], {}, {}
    for line in open(os.path.join(sys.argv[2], 'wifi-cards.txt'), encoding='utf-8'):
        if line.strip() and line[0] != '#':
            driver, card = line.rstrip('\n').split('\t')
            cards.setdefault(driver, []).append(card)
    out += ['\t'.join(['chip', driver, ' '.join(ids)]) for driver, ids in sorted(cards.items())]
    for line in open(os.path.join(sys.argv[2], 'wifi-files.txt'), encoding='utf-8'):
        if line[0] == '#':
            if ' = https://' in line:
                name, url = line[1:].strip().split(' = ')
                address[name] = url
            continue
        target, size, sha, drivers, source, path, licences = line.rstrip('\n').split('\t')
        if source not in address:
            print('Left out, no fixed address:', target)
            continue
        out.append('\t'.join(['wifi', target.replace('/', '\\'), size, sha, drivers.replace(',', ' '), licences,
                              address[source].replace('PATH', path)]))
    open(lists + 'wifi.lst', 'w', newline='\n').write('\n'.join(out) + '\n')
    print(len(out) - 1, 'lines')
    sys.exit()

folder = sys.argv[1] if len(sys.argv) > 1 else tempfile.mkdtemp()
out = ['# Made by media/pawos/extras/make_list.py. What the columns are: list.c']
for part, target, url, member, licence in FILES:
    path = os.path.join(folder, url.rsplit('/', 1)[1])
    if not os.path.exists(path):
        with urllib.request.urlopen(url, timeout=60) as r, open(path + '.part', 'wb') as f:
            f.write(r.read())
        os.rename(path + '.part', path)
    pack = open(path, 'rb').read()
    if member == '*':
        data = bz2.decompress(pack)
    else:
        tar = subprocess.run(['zstd', '-dc', path], check=True, capture_output=True).stdout
        data = tarfile.open(fileobj=io.BytesIO(tar)).extractfile(member).read()
    sha = lambda b: hashlib.sha256(b).hexdigest()
    if os.path.basename(path) == CISCO[0]:
        assert sha(data) == CISCO[1], "Not the file that the Player knows"
    known = [f for f in PICTURES if f['target'] == target]
    assert not known or (known[0]['package_sha256'], known[0]['dll_sha256']) == (sha(pack), sha(data)), target
    out.append('\t'.join([part, target, str(len(data)), sha(data), member, str(len(pack)), sha(pack), licence, url]))
    print(target, len(data), 'from', len(pack))
open(lists + 'extras.lst', 'w', newline='\n').write('\n'.join(out) + '\n')
