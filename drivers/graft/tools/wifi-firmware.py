#!/usr/bin/env python3
"""wifi-firmware.py LINUX-FIRMWARE.git OUT [REGULATORY.DB ITS-LICENCE] : gathers the firmware the grafted Wi-Fi drivers may ask for, unchanged, with its licences.
It also writes the two lists Setup's box for closed drivers works from: OUT/wifi-files.txt and OUT/wifi-cards.txt (from our .inf files). The files themselves never go into PawOS's repository.
Which files belong together and under which terms comes from WHENCE, linux-firmware's own list. Linux 7.4's limits are written in below."""
import os, re, subprocess, sys
git, out = sys.argv[1:3]; regdb = sys.argv[3:5]
show = lambda p: subprocess.run(['git', '-C', git, 'show', 'HEAD:' + p], capture_output=True, check=True).stdout
have = set(subprocess.run(['git', '-C', git, 'ls-tree', '-r', '--name-only', 'HEAD'], capture_output=True, text=True, check=True).stdout.split('\n'))
licence = {os.path.basename(p): p for p in have if re.search(r'LICEN|NOTICE|/GPL-2\.0$', p)}
want = {'iwlwifi': r'iwlwifi-', 'rtw89': r'rtw89/', 'ath10k': r'ath10k/(?!WCN3990)', 'ath11k': r'ath11k/(WCN6855|QCA6390|QCN9074|QCA2066|QCA6698AQ)/',
        'ath12k': r'ath12k/(WCN7850|QCN9274|QCC2072)/', 'mt76': r'mt7662(_rom_patch)?\.bin|mediatek/(mt7610[eu]|mt7650e|mt7662|mt7615|mt7663|WIFI_\w*(MT7902|MT7961|MT7922)|mt792[578]/(?!BT))|mt76(1|6)\w*u\.bin',
        'rtw88': r'rtw88/', 'rtl8xxxu': r'rtlwifi/(rtl8188[ef]u|rtl8192[cf]u|rtl8192eu_nic|rtl8710bu|rtl8723au|rtl8723bu_nic)', 'mt7601u': r'mt7601u\.bin',
        'rt2800u': r'rt2870\.bin', 'ath9ku': r'ath9k_htc/|htc_(9271|7010)\.fw|carl9170-1\.fw', 'brcmfmac': r'brcm/brcmfmac\w+(-pcie\S*|\.bin)$', 'brcmsmac': r'brcm/bcm43xx(_hdr)?-0\.fw',
        'usbnet': r'rtl_nic/rtl815[2-9]\w*', 'r8169': r'rtl_nic/rtl(8168|8125|8126|8127|8105|8106|8107|8261|8402|8411|9151)'}
def family(d):  # the names linux-firmware uses, and our folders
    for start, ours in (('mt7601u', 'mt7601u'), ('mt7', 'mt76'), ('rtl8', 'rtl8xxxu'), ('rt28', 'rt2800u'), ('ath9k_htc', 'ath9ku'), ('carl9170', 'ath9ku'), ('r8152', 'usbnet')):
        if d.startswith(start): return ours
    return d
files, terms, under = {}, {}, {}
for part in re.split(r'\n-{20,}\n', show('WHENCE').decode()):
    m = re.search(r'^Driver: (\S+?):? ', part, re.M)
    if not m or family(m[1]) not in want: continue
    f = family(m[1]); some = False
    links = re.findall(r'^Link: (\S+) -> (\S+)', part, re.M)
    for name, src in [(n, n) for n in re.findall(r'^(?:File|RawFile): "?([^"\n]+?)"?$', part, re.M)] + [(n, os.path.normpath(os.path.join(os.path.dirname(n), t))) for n, t in links]:
        if not re.match(want[f], name): continue
        files[name] = (f, src); some = True; named = under.setdefault(name, set()); named.update(set(re.findall(r'\b(?:LICEN[CS]E|NOTICE)[\w.+-]*\w', part)) & set(licence))
    if some:
        if 'carl9170-1.fw' in part: named = under['carl9170-1.fw'] = {'GPL-2.0'}; terms.setdefault('GPL-2.0', set()).add(f)
        lic = re.search(r'^Licen[cs]e:(.*?)(?=\n\S|\Z)', part, re.M | re.S)[1]
        got = sorted(set(re.findall(r'\b(?:LICEN[CS]E|NOTICE)[\w.+-]*\w', part)) & set(licence))
        if not got: print('no licence file named for', m[1], lic)
        for g in got: terms.setdefault(g, set()).add(f)
best = {}  # Intel: one file for each chip, the newest Linux 7.4 takes
for n in list(files):
    m = re.fullmatch(r'iwlwifi-(.+)-(c?)(\d+)\.ucode', n)
    if not m: continue
    v = (bool(m[2]), int(m[3]))
    if m[2] and v[1] > 109 or m[1] in ('3945', '4965'): del files[n]; continue
    if m[1] in best and best[m[1]][0] > v: del files[n]; continue
    if m[1] in best: del files[best[m[1]][1]]
    best[m[1]] = (v, n)
os.makedirs(out, exist_ok=True); size = {}
def whole(p):  # where the file really is, and the file: the repository may have links of its own
    mode = subprocess.run(['git', '-C', git, 'ls-tree', 'HEAD', p], capture_output=True, text=True).stdout
    if mode.startswith('120000'): return whole(os.path.normpath(os.path.join(os.path.dirname(p), show(p).decode())))
    return p, show(p)
def drivers(f, n):  # our .sys files that ask for it
    if f == 'brcmfmac': return 'lxbrcmfmac' if '-pcie' in n else 'lxbrcmfmacu'
    return {'rtw88': 'lxrtw88,lxrtw88u', 'rtw89': 'lxrtw89,lxrtw89u', 'mt76': 'lxmt76,lxmt76u'}.get(f, 'lx' + f)
sums, rows = [], []
import hashlib
for n, (f, src) in sorted(files.items()):
    if src not in have: print('missing', n, src); continue
    real, d = whole(src); p = os.path.join(out, 'firmware', n)
    os.makedirs(os.path.dirname(p), exist_ok=True); open(p, 'wb').write(d); size[f] = size.get(f, 0) + len(d)
    h = hashlib.sha256(d).hexdigest(); sums.append(h + '  firmware/' + n)
    rows.append((n, len(d), h, drivers(f, n), 'linux-firmware', real, ','.join(sorted(under[n]))))
os.makedirs(out + '/firmware/licences', exist_ok=True)
head = subprocess.run(['git', '-C', git, 'log', '-1', '--format=%H %cs'], capture_output=True, text=True).stdout.strip()
for t in sorted(terms): open(out + '/firmware/licences/' + t, 'wb').write(show(licence[t]))
open(out + '/firmware/licences/WHICH-IS-FOR-WHAT.txt', 'w').write(f'From linux-firmware (git.kernel.org), commit {head}, unchanged.\n' + ''.join(f'{t}: {", ".join(sorted(terms[t]))}\n' for t in sorted(terms)))
for t in sorted(terms):
    d = show(licence[t]); rows.append(('licences/' + t, len(d), hashlib.sha256(d).hexdigest(), '*', 'linux-firmware', licence[t], ''))
if regdb:  # which channels each country allows; free (ISC), so it could come with PawOS itself
    for src, n in zip(regdb, ('regulatory.db', 'licences/LICENSE.regulatory.db')):
        d = open(src, 'rb').read(); open(f'{out}/firmware/{n}', 'wb').write(d); h = hashlib.sha256(d).hexdigest(); sums.append(h + '  firmware/' + n)
        rows.append((n, len(d), h, '*', 'wireless-regdb', os.path.basename(n).replace('LICENSE.regulatory.db', 'LICENSE'), 'LICENSE.regulatory.db' if n == 'regulatory.db' else ''))
open(out + '/wifi-files.txt', 'w').write(f"""# Closed files for Wi-Fi chips, unchanged. Made by drivers/graft/tools/wifi-firmware.py
# linux-firmware = https://gitlab.com/kernel-firmware/linux-firmware/-/raw/{head.split()[0]}/PATH
# target below system32\\drivers\\firmware, bytes, SHA-256, our drivers that ask for it (* = always), source, PATH there, licence files (below licences/). Tabs between them.
""" + ''.join('\t'.join(map(str, r)) + '\n' for r in sorted(rows)))
open(out + '/SHA256SUMS', 'w').write('\n'.join(sums) + '\n')
print(len(sums), 'files'); print({k: f'{v/1e6:.1f} MB' for k, v in size.items()}); print({t: sorted(s) for t, s in terms.items()})
here = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); cards = []
for d in sorted({d for r in rows for d in r[3].split(',')} - {'*'}):
    inf = open(f'{here}/{d[2:]}/net{d}.inf', encoding='latin-1').read()
    cards += [f'{d}\t{i}\n' for i in sorted(set(re.findall(r'^%.*?((?:PCI|USB)\\[^\s;,]+)', inf, re.M)))]
open(out + '/wifi-cards.txt', 'w').write('# Which of our drivers takes which card or stick, from drivers/graft. Driver, then hardware id. Tab between them. A driver may stand in many lines.\n' + ''.join(cards))
print(len(cards), 'cards')
