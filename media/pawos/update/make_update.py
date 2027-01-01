#!/usr/bin/env python3
"""Makes an update for PawOS, and signs it. README.md beside it says how to use it, what the files look like is in
base/applications/pawupdate/FORMAT.md.

  make_update.py key KEY.pem [--no-password]          a new key, locked with a password
  make_update.py show KEY.pem                         its public half (or KEY.pem is only that), for base/applications/pawupdate/keys.h
  make_update.py tree BOOTCD.ISO FOLDER               what Setup would put on a PC from this disc
  make_update.py record FOLDER FILE                   the little that later updates have to know about a version
  make_update.py make --old FOLDER-or-RECORD ... --new FOLDER --version 0.2 --parts FILE --news FILE --out FOLDER [--key KEY.pem]
  make_update.py lists --number N --out FOLDER [--key KEY.pem] FILE...
  make_update.py sign KEY.pem FILE                    signs FILE, which "make" leaves unsigned without --key

Needs Python 3 with zstandard, and openssl. "tree" also needs 7z.
"""
import argparse, collections, fnmatch, getpass, gzip, hashlib, json, os, re, shutil, struct, subprocess, sys, tempfile

HEAD = b'PAWOS SIGNED 1\n'


def openssl(*args, data=None):
    return subprocess.run(['openssl', *args], input=data, stdout=subprocess.PIPE, check=True).stdout


# ---- the key ----

def make_key(path, password=True):
    if os.path.exists(path):
        sys.exit(f'{path} is there already. A key that is lost or written over can never sign an update again.')
    old = os.umask(0o077)
    if password:
        # openssl asks for the password itself, twice, so it is in no command line and in no memory of ours
        subprocess.run(['openssl', 'genpkey', '-algorithm', 'EC', '-pkeyopt', 'ec_paramgen_curve:P-256', '-aes-256-cbc', '-out', path],
                       check=True)
    else:
        openssl('genpkey', '-algorithm', 'EC', '-pkeyopt', 'ec_paramgen_curve:P-256', '-out', path)
    os.umask(old)


def public(path):
    half = ['-pubin'] if b'BEGIN PUBLIC KEY' in open(path, 'rb').read() else []
    der = openssl('pkey', *half, '-in', path, '-pubout', '-outform', 'DER')
    assert len(der) == 91 and der[26] == 4      # a P-256 key ends with 4, x, y
    return der[27:]


def sign(path, text):
    der = openssl('dgst', '-sha256', '-sign', path, data=text)
    # SEQUENCE { INTEGER r, INTEGER s } to 32 + 32 bytes
    at, out = 2, b''
    for _ in range(2):
        size = der[at + 1]
        out += int.from_bytes(der[at + 2:at + 2 + size], 'big').to_bytes(32, 'big')
        at += 2 + size
    return HEAD + out.hex().encode() + b'\n' + text


# ---- a version of PawOS: {"files": {path: [hash, size]}, "registry": {key-TAB-name: [type, hex]}} ----

def read_inf(path):
    data = open(path, 'rb').read()
    text = data.decode('utf-16') if data[:2] in (b'\xff\xfe', b'\xfe\xff') else data.decode('utf-8-sig', 'replace')
    text = re.sub(r'\\[ \t]*\r?\n[ \t]*', '', text)
    lines, section, strings = [], '', {}
    for line in text.splitlines():
        line = line.strip()
        m = re.match(r'\[(.*?)\]', line)
        if m:
            section = m[1].lower()
        elif section.startswith('strings') and '=' in line and not line.startswith(';'):
            name, value = line.split('=', 1)
            strings.setdefault(name.strip().strip('"').lower(), value.strip().strip('"'))
        elif section.startswith('addreg') and line and not line.startswith(';'):
            lines.append(line)
    return lines, strings


def fields(line):
    out, at = [], 0
    while at <= len(line):
        while at < len(line) and line[at] in ' \t':
            at += 1
        if at < len(line) and line[at] == '"':
            piece, at = '', at + 1
            while at < len(line):
                if line[at] == '"':
                    if line[at + 1:at + 2] != '"':
                        break
                    at += 1
                piece += line[at]
                at += 1
            at = line.find(',', at)
            at = len(line) if at < 0 else at
        else:
            end = min([i for i in (line.find(',', at), line.find(';', at)) if i >= 0], default=len(line))
            piece = line[at:end].strip()
            at = end
        out.append(piece)
        if at >= len(line) or line[at] != ',':
            break
        at += 1
    return out


ROOTS = {'HKLM': '', 'HKCR': 'SOFTWARE\\Classes\\'}


def registry(paths):
    values, skipped = {}, 0
    for path in paths:
        lines, strings = read_inf(path)
        for line in lines:
            f = [re.sub(r'%([^%\\]+)%', lambda m: strings.get(m[1].lower(), m[0]), x) for x in fields(line)]
            f += [''] * (4 - len(f))
            root, key, name, flags = f[0].upper(), f[1].strip('\\'), f[2], int(f[3] or '0', 0)
            full = (ROOTS.get(root, '') + key)
            if root not in ROOTS or not re.match(r'(SOFTWARE|SYSTEM\\CurrentControlSet)\\', full, re.I):
                skipped += 1            # settings of each user are the user's
                continue
            if flags & 0x10 or flags & 0x4 or '\t' in full + name or len(full) >= 480 or len(name) >= 256:
                continue                # only a key, or a value to delete
            data, kind = f[4:], flags & 0xffff0001
            if kind == 0:
                kind, raw = 1, (data[0] if data else '').encode('utf-16le') + b'\0\0'
            elif kind == 0x20000:
                kind, raw = 2, (data[0] if data else '').encode('utf-16le') + b'\0\0'
            elif kind == 0x10000:
                kind, raw = 7, b''.join(x.encode('utf-16le') + b'\0\0' for x in data if x) + b'\0\0'
                if flags & 8:           # adds to what is there
                    skipped += 1
                    continue
            elif kind == 0x10001:
                try:
                    kind, raw = 4, struct.pack('<I', int(data[0], 0) & 0xffffffff)
                except (ValueError, IndexError):
                    continue
            elif kind & 1:
                kind, raw = (kind >> 16) or 3, bytes(int(x, 16) for x in data if x)
            else:
                kind, raw = 0, b''
            if len(raw) < 65536:
                values[full + '\t' + name] = [kind, raw.hex()]
    return values, skipped


def version_of(path):
    """a folder from "tree", or a record"""
    if os.path.isfile(path):
        return json.load(gzip.open(path))
    files = {}
    for top, _, names in os.walk(os.path.join(path, 'files')):
        for name in names:
            full = os.path.join(top, name)
            files[os.path.relpath(full, os.path.join(path, 'files')).replace('/', '\\')] = [
                hashlib.sha256(open(full, 'rb').read()).hexdigest(), os.path.getsize(full)]
    infs = [os.path.join(path, n) for n in sorted(os.listdir(path)) if n.endswith('.inf')]
    values, skipped = registry(infs)
    if skipped:
        print(f'{path}: {skipped} settings are for users, or add to lists. Updates leave those alone.')
    return {'files': files, 'registry': values}


# ---- from a disc ----

def tree(iso, out):
    """The cabinet on the disc, sorted into folders the way Setup does it"""
    os.makedirs(os.path.join(out, 'files'))
    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run(['7z', 'x', '-y', f'-o{tmp}/iso', iso], check=True, stdout=subprocess.DEVNULL)
        source = next(os.path.join(t, d) for t, dirs, _ in os.walk(f'{tmp}/iso') for d in dirs if d.lower() == 'amd64')
        names = {os.path.relpath(os.path.join(top, n), source).lower(): os.path.join(top, n)
                 for top, _, found in os.walk(source) for n in found}
        infs = [open(names[n], 'rb').read() for n in ('txtsetup.sif', 'reactos.inf')]
        place(names, cabinet(names['reactos.cab'], f'{tmp}/cab'), infs, out)
        # the 32-bit half has the same names in a cabinet of its own
        if 'wow64.cab' in names:
            place({}, cabinet(names['wow64.cab'], f'{tmp}/cab32'), [b'', open(names['wow64.inf'], 'rb').read()], out)


def cabinet(path, folder):
    """Every file in the cabinet, by name. A name can be there more than once (the two comctl32.dll), so each has a list."""
    os.makedirs(folder)
    listing = subprocess.run(['7z', 'l', '-slt', path], check=True, capture_output=True, text=True).stdout.split('----------')[1]
    found, count = {}, 0
    # all of them one after the other, in the order of the list
    with subprocess.Popen(['7z', 'x', '-so', path], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL) as out:
        for name, size in re.findall(r'^Path = (.*)\nSize = (\d+)$', listing, re.M):
            count += 1
            target = os.path.join(folder, str(count))
            with open(target, 'wb') as f:
                data = out.stdout.read(int(size))
                if len(data) != int(size):
                    sys.exit(f'{path}: {name} is too short')
                f.write(data)
            found.setdefault(name.replace('\\', '/').lower(), []).append(target)
        if out.stdout.read(1):
            sys.exit(f'{path}: more in it than in its list')
    return found


def place(names, cab, infs, out):
    folders, section, count = {}, '', 0
    # the first line with a name means the first file with that name, like in Setup
    seen = collections.Counter()

    def text(data):
        return data.decode('utf-16') if data[:2] == b'\xff\xfe' else data.decode('utf-8-sig', 'replace')

    def put(source, folder, name):
        folder = folder.strip('\\/').replace('\\', '/')
        # the first start takes this one to its own folder
        if name.lower() == 'iexplore.exe' and folder == 'W':
            folder = 'S/Program Files/Internet Explorer'
        # in Setup's lists a folder with a backslash first is on the drive, any other in Windows
        target = os.path.join(out, 'files', folder, name)
        os.makedirs(os.path.dirname(target), exist_ok=True)
        shutil.copyfile(source, target)

    for data, kind in zip(infs, ('sif', 'inf')):
        for line in text(data).splitlines():
            line = line.split(';')[0].strip()
            m = re.match(r'\[(.*?)\]', line)
            if m:
                section = m[1].lower()
                continue
            if '=' not in line:
                continue
            left, right = (x.strip().strip('"') for x in line.split('=', 1))
            if section in ('directories', 'winntdirectories'):
                right = right.split(',')[0].strip().strip('"')
                folders[kind, left.lower()] = ('S/' if right.startswith('\\') and len(right) > 1 else 'W/') + right.strip('\\')
            elif section == 'sourcefiles':
                base = left.replace('\\', '/').lower()
                where = folders.get((kind, right.split(',')[0].strip().lower()))
                if base not in cab:
                    continue
                if len(cab[base]) <= seen[base]:
                    sys.exit(f'{line}: the cabinet has fewer files with that name')
                if where:
                    put(cab[base][seen[base]], where, os.path.basename(left.replace('\\', '/')))
                    count += 1
                seen[base] += 1
            # what the disc itself starts with: the kernel, the drivers for drives. For one processor and for several.
            elif section in ('sourcedisksfiles', 'sourcedisksfiles.amd64', 'files.x64_up', 'files.x64_mp'):
                f = [x.strip().strip('"') for x in right.split(',')] + [''] * 13
                where, there = folders.get((kind, f[7].lower())), folders.get((kind, f[12].lower()))
                source = names.get('/'.join(x for x in ((there or 'W/')[2:].replace('\\', '/').strip('/').lower(), left.lower()) if x))
                if not source or not where:
                    sys.exit(f'{line}: the disc has no such file')
                put(source, where, f[10] or left)
                count += 1
    for name in sorted(names):
        if name.endswith('.inf') and re.match(r'hive(sys|sft|cls)|registry|caroots', name):
            shutil.copyfile(names[name], os.path.join(out, name))
    # hives first, the rest changes them
    for name in sorted(cab):
        if re.match(r'(.*/)?(hive(sys|sft|cls)|registry|caroots)\.inf$', name):
            shutil.copyfile(cab[name][0], os.path.join(out, os.path.basename(name)))
    print(f'{count} files')


# ---- the update ----

# Files that belong to one PC, or that can't be changed by an update (the loader: FORMAT.md)
NEVER = [r'W\system32\config\*', r'W\UpdateFiles\*', r'S\freeldr*', r'S\loader\*', r'S\boot*', r'S\efi\*', r'S\Documents and Settings\*',
         r'W\win.ini', r'W\system.ini']


def matches(path, patterns):
    return any(fnmatch.fnmatchcase(path.lower(), p.lower()) for p in patterns)


def read_parts(path):
    parts = []
    for line in open(path, encoding='utf-8'):
        line = line.rstrip('\n')
        if line.startswith('Part: '):
            parts.append((line[6:].split('|')[0], line, []))
        elif line.strip() and not line.startswith('#'):
            parts[-1][2].append(line.strip())
    if parts[-1][2]:
        sys.exit('The last part takes everything that no other part wants, so it has no files listed')
    return parts


def make(args):
    import zstandard
    olds = [version_of(p) for p in args.old]
    new = version_of(args.new)
    parts = read_parts(args.parts)
    part_of = lambda path: next((p[0] for p in parts[:-1] if matches(path, p[2])), parts[-1][0])
    last = parts[-1][0]
    lines, sizes = [], {p[0]: 0 for p in parts}
    os.makedirs(args.out, exist_ok=True)
    pack_name, list_name = f'pawos-{args.version}.pack', f'pawos-{args.version}.list'
    old_files = [{k.lower(): v for k, v in o['files'].items()} for o in olds]
    known_all = lambda path: sorted({o[path.lower()][0][:16] for o in old_files if path.lower() in o})
    offset = 0
    with open(os.path.join(args.out, pack_name), 'wb') as pack:
        for path in sorted(new['files'], key=str.lower):
            sha, size = new['files'][path]
            if matches(path, NEVER):
                continue
            known = [k for k in known_all(path) if k != sha[:16]]
            # what no earlier version had differently goes in too: the PC may miss it, or have it broken
            data = open(os.path.join(args.new, 'files', path.replace('\\', '/')), 'rb').read()
            packed = zstandard.ZstdCompressor(level=args.level, write_content_size=True).compress(data)
            pack.write(packed)
            part = part_of(path)
            lines.append('\t'.join(['F', part, sha, str(size), str(offset), str(len(packed)), ','.join(known) or '-', path]))
            offset += len(packed)
            if not all(o.get(path.lower(), [0])[0] == sha for o in old_files):
                sizes[part] += len(packed)
    if offset >= 2 << 30:
        sys.exit('The pack is too big for GitHub (2 GB)')
    have = {p.lower() for p in new['files']}
    for path in sorted({p for o in olds for p in o['files']}, key=str.lower):
        if path.lower() not in have and not matches(path, NEVER):
            have.add(path.lower())
            lines.append('\t'.join(['D', part_of(path), ','.join(known_all(path)), path]))

    old_values = [{k.lower(): v for k, v in o['registry'].items()} for o in olds]
    was = lambda name: ','.join(sorted({o[name.lower()][1] if name.lower() in o else '-' for o in old_values}))
    done = set()
    for name, (kind, raw) in sorted(new['registry'].items()):
        done.add(name.lower())
        if any(o.get(name.lower(), [None, None]) != [kind, raw] for o in old_values):
            lines.append('\t'.join(['V', last, name, str(kind), raw, was(name)]))
    for name in sorted({n for o in olds for n in o['registry']}):
        if name.lower() not in done:
            done.add(name.lower())
            lines.append('\t'.join(['X', last, name, was(name)]))

    text = ('\n'.join(lines) + '\n').encode()
    packed = struct.pack('<Q', len(text)) + zstandard.ZstdCompressor(level=19).compress(text)
    open(os.path.join(args.out, list_name), 'wb').write(packed)
    news = open(args.news, encoding='utf-8').read().strip()
    note = [f'Kind: system', f'Version: {args.version}', f'Date: {args.date}', f'Where: v{args.version}',
            f'List: {hashlib.sha256(packed).hexdigest()} {len(packed)} {list_name}', f'Pack: {offset} {pack_name}']
    note += [p[1] for p in parts]
    finish(args, 'update.txt', '\n'.join(note) + '\n\n' + news + '\n')
    for p in parts:
        print(f'{p[0]}: about {sizes[p[0]] / 1e6:.1f} MB for somebody with the version before')
    print(f'{len(lines)} lines, whole pack {offset / 1e6:.1f} MB')


def lists(args):
    note = ['Kind: lists', f'Number: {args.number}', f'Date: {args.date}', 'Where: lists']
    os.makedirs(args.out, exist_ok=True)
    for path in args.files:
        data = open(path, 'rb').read()
        name = os.path.basename(path)
        open(os.path.join(args.out, name), 'wb').write(data)
        note.append(f'File: {hashlib.sha256(data).hexdigest()} {len(data)} {name}')
    finish(args, 'lists.txt', '\n'.join(note) + '\n')


def finish(args, name, text):
    path = os.path.join(args.out, name)
    data = text.encode()
    open(path, 'wb').write(sign(args.key, data) if args.key else data)
    if not args.key:
        print(f'{path} is not signed yet. make_update.py sign KEY.pem {path}')


def main():
    import datetime
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    s = p.add_subparsers(dest='what', required=True)
    c = s.add_parser('key'); c.add_argument('key'); c.add_argument('--no-password', action='store_true')
    c = s.add_parser('show'); c.add_argument('key')
    c = s.add_parser('tree'); c.add_argument('iso'); c.add_argument('out')
    c = s.add_parser('record'); c.add_argument('tree'); c.add_argument('out')
    c = s.add_parser('sign'); c.add_argument('key'); c.add_argument('file')
    today = datetime.date.today().isoformat()
    c = s.add_parser('make')
    c.add_argument('--old', action='append', required=True); c.add_argument('--new', required=True)
    for name in ('version', 'parts', 'news', 'out'):
        c.add_argument('--' + name, required=True)
    c.add_argument('--key'); c.add_argument('--date', default=today); c.add_argument('--level', type=int, default=12)
    c = s.add_parser('lists')
    c.add_argument('--number', type=int, required=True); c.add_argument('--out', required=True); c.add_argument('--key')
    c.add_argument('--date', default=today); c.add_argument('files', nargs='+')
    a = p.parse_args()
    if a.what == 'key':
        make_key(a.key, not a.no_password)
    elif a.what == 'show':
        print(public(a.key).hex())
    elif a.what == 'tree':
        tree(a.iso, a.out)
    elif a.what == 'record':
        json.dump(version_of(a.tree), gzip.open(a.out, 'wt'))
    elif a.what == 'sign':
        data = open(a.file, 'rb').read()
        if data.startswith(HEAD):
            sys.exit('That one is signed already')
        # so nobody signs something else by mistake
        print(data[:3000].decode('utf-8', 'replace'))
        if input('Sign this? Type yes: ') == 'yes':
            open(a.file, 'wb').write(sign(a.key, data))
    elif a.what == 'make':
        make(a)
    else:
        lists(a)


if __name__ == '__main__':
    main()
