#!/usr/bin/env python3
"""Makes programs.cab, the list of programs that PawOS offers, out of the .txt files here.

  make-list.py          only pack the list
  make-list.py --check  first download every program and compare its size and SHA1
  make-list.py --fill   the same, but write the new size and SHA1 into the .txt files

Only add a program after it was installed and started in PawOS. README.md has the rules.
"""
import glob, hashlib, os, re, struct, sys, urllib.request, zlib

HERE = os.path.dirname(os.path.abspath(__file__))

def fingerprint(url):
    request = urllib.request.Request(url, headers={'User-Agent': 'PawOS-program-list'})
    sha, size = hashlib.sha1(), 0
    with urllib.request.urlopen(request, timeout=60) as reply:
        while block := reply.read(1 << 20):
            sha.update(block)
            size += len(block)
    return sha.hexdigest(), str(size)

def check(path, fill):
    text = open(path, encoding='utf-8').read()
    url = re.search(r'^URLDownload = (\S+)', text, re.M)[1]
    sha, size = fingerprint(url)
    good = f'SHA1 = {sha}\n' in text and f'SizeBytes = {size}\n' in text
    print('good   ' if good else 'CHANGED', os.path.basename(path), size, sha)
    if fill and not good:
        text = re.sub(r'^SHA1 = .*$', f'SHA1 = {sha}', text, flags=re.M)
        text = re.sub(r'^SizeBytes = .*$', f'SizeBytes = {size}', text, flags=re.M)
        open(path, 'w', encoding='utf-8', newline='\n').write(text)
    return good or fill

def checksum(data):
    """The cabinet format's own: all four-byte words xored, the rest from high to low"""
    whole = len(data) & ~3
    total = 0
    for word, in struct.iter_unpack('<I', data[:whole]):
        total ^= word
    return total ^ int.from_bytes(data[whole:], 'big')

def cabinet(files):
    """files: [(name, bytes)]. One folder, MSZIP. The dates are fixed: same files, same cabinet."""
    data = b''.join(content for _, content in files)
    blocks, last = [], b''
    for at in range(0, len(data), 32768):
        part = data[at:at + 32768]
        packer = zlib.compressobj(9, zlib.DEFLATED, -15, 9, zlib.Z_DEFAULT_STRATEGY, last) if last \
            else zlib.compressobj(9, zlib.DEFLATED, -15)
        packed = b'CK' + packer.compress(part) + packer.flush()
        sizes = struct.pack('<HH', len(packed), len(part))
        blocks.append(struct.pack('<I', checksum(sizes) ^ checksum(packed)) + sizes + packed)
        last = part
    entries, at = b'', 0
    for name, content in files:
        entries += struct.pack('<IIHHHH', len(content), at, 0, 0x5C21, 0, 0x20) + name.encode('ascii') + b'\0'
        at += len(content)
    first_file = 36 + 8
    first_data = first_file + len(entries)
    size = first_data + sum(map(len, blocks))
    return (struct.pack('<4sIIIIIBBHHHHH', b'MSCF', 0, size, 0, first_file, 0, 3, 1, 1, len(files), 0, 0, 0)
            + struct.pack('<IHH', first_data, len(blocks), 1) + entries + b''.join(blocks))

def main():
    lists = sorted(glob.glob(os.path.join(HERE, '*.txt')))
    if '--check' in sys.argv or '--fill' in sys.argv:
        if not all([check(path, '--fill' in sys.argv) for path in lists]):
            sys.exit('Some programs changed. Look why, then use --fill.')
    files = []
    for path in lists:
        text = open(path, encoding='utf-8').read()
        name = os.path.basename(path)
        if 'SHA1 = \n' in text or not os.path.exists(os.path.join(HERE, 'icons', name[:-4] + '.ico')):
            sys.exit(f'{name}: no SHA1 or no icon')
        # The program reads them as UTF-16
        files.append((name, b'\xff\xfe' + text.replace('\n', '\r\n').encode('utf-16-le')))
    for path in sorted(glob.glob(os.path.join(HERE, 'icons', '*.ico'))):
        files.append(('icons\\' + os.path.basename(path), open(path, 'rb').read()))
    open(os.path.join(HERE, 'programs.cab'), 'wb').write(cabinet(files))
    print(f'programs.cab: {len(lists)} programs')

main()
