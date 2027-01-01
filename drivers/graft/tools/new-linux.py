#!/usr/bin/env python3
"""Move the graft to another Linux version. See "Moving to a newer Linux" in README.md.

  new-linux.py settings LINUX         ask Linux's own setup program for our settings (kernel/settings.txt)
  new-linux.py try LINUX [WORD...]    compile everything against it, outside the source tree, and list what's wrong
                                      WORD: only files with that in their name
                                      --with-amd: AMD's driver too. --with-nvidia: Nouveau, for GeForce cards.
                                      --with-xe: Intel's newest chips. --with-i915: Intel's older ones
  new-linux.py words LINUX            what is still missing, who asks for it, and which Linux file has it (right after "try" with the same --family)
  new-linux.py join LINUX OUT.obj     after try --with-amd and so on: that whole driver as one file, for
                                      -DGRAFT_AMD=, -DGRAFT_NVIDIA=, -DGRAFT_XE= or -DGRAFT_I915=. One of them at a time
  new-linux.py take LINUX             copy exactly the files we need to linux/, unchanged, with their checksums

A family (kernel/families/NAME) is a kind of driver with settings, Linux files and translator parts of its own, such as net.
Drivers of a family carry FAMILY NAME in their CMakeLists.txt. "try LINUX --family NAME" compiles only that family.

LINUX is an unpacked linux-X.Y.tar.xz from kernel.org. Check its sha256 first. Work goes to $GRAFT_WORK (/tmp/graft-work).
"""
import collections, hashlib, json, os, re, shutil, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

GRAFT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
KERNEL = GRAFT + '/kernel'
WORK = os.environ.get('GRAFT_WORK', '/tmp/graft-work')
# drivers too big to keep here: where Linux has them, what they need besides kernel/files.txt, and their family if they have one
BIG = {'amd': ('drivers/gpu/drm/amd/', '/files-amd.txt', ''), 'nvidia': ('drivers/gpu/drm/nouveau/', '/files-nvidia.txt', 'nvidia'),
       'xe': ('drivers/gpu/drm/xe/', '/files-xe.txt', 'intel'), 'i915': ('drivers/gpu/drm/i915/', '/files-i915.txt', 'intel')}
# files that Linux's build wants because of a setting that settings.txt switches off afterwards
SKIP = {'drivers/gpu/drm/drm_gpusvm.c', 'drivers/gpu/drm/xe/xe_userptr.c'}
CPUS = os.cpu_count() or 1


def read(p): return open(p).read()
def lines(p): return [l for l in read(p).split('\n') if l and not l.startswith('#')]
def own(): return sorted(f[:-2] for f in os.listdir(KERNEL) if f.endswith('.c'))
def version(linux):
    m = dict(re.findall(r'^(VERSION|PATCHLEVEL|SUBLEVEL) = (\d+)', read(linux + '/Makefile'), re.M))
    return f"{m['VERSION']}.{m['PATCHLEVEL']}" + (f".{m['SUBLEVEL']}" if m['SUBLEVEL'] != '0' else '')


def families(): return sorted(os.listdir(KERNEL + '/families')) if os.path.isdir(KERNEL + '/families') else []


def settings(linux):
    base = lines(KERNEL + '/settings.txt')
    for f in families():  # a family's own line beats the common one. One without settings.txt sits on top of another
        if not os.path.exists(f'{KERNEL}/families/{f}/settings.txt'): continue
        more = lines(f'{KERNEL}/families/{f}/settings.txt')
        key = lambda l: l.split()[-1].split('=')[0]
        mine = {key(l) for l in more}
        settings_for(linux, [l for l in base if key(l) not in mine] + more, f'{KERNEL}/families/{f}/include/graft')
        if any(b[2] == f for b in BIG.values()): open(f'{WORK}/make-{f}.txt', 'w').write(what_linux_builds(linux))
        if f == 'intel': subprocess.run(['make', '-C', linux, 'drivers/gpu/drm/xe/xe_wa.o'], stdout=subprocess.DEVNULL, check=True)  # makes two headers on the way
    settings_for(linux, base, KERNEL + '/include/graft')  # last, so Linux's folder stays set up for the common one


def settings_for(linux, want, where):
    os.makedirs(where, exist_ok=True)
    ask = [l for l in want if l.startswith('CONFIG_')]
    os.makedirs(WORK, exist_ok=True)
    open(WORK + '/ask', 'w').write('\n'.join(ask) + '\n')
    env = dict(os.environ, KCONFIG_ALLCONFIG=WORK + '/ask')
    with open(WORK + '/setup.log', 'w') as log:
        subprocess.run(['make', '-C', linux, 'allnoconfig'], env=env, stdout=log, stderr=log, check=True)
        subprocess.run(['make', '-C', linux, f'-j{CPUS}', 'prepare'], stdout=log, stderr=log, check=True)
    got = read(linux + '/.config').split('\n')
    for l in ask:
        k = l.split('=')[0]
        if (l.endswith('=n') and any(g.startswith(k + '=') for g in got)) or (not l.endswith('=n') and l not in got):
            print('Linux did not take the setting', l)
    out = read(linux + '/include/generated/autoconf.h').split('\n')
    out = [re.sub(r'^(#define CONFIG_\w+)_MODULE 1$', r'\1 1', l) for l in out]  # we have no modules: everything is built in
    drop = {l.split()[1] for l in want if l.startswith('without ')}
    out = [l for l in out if len(l.split()) < 2 or l.split()[1] not in drop]
    have = {l.split()[1] for l in out if l.startswith('#define')}
    out += [f'#define {l.split()[1]} 1' for l in want if l.startswith('with ') and l.split()[1] not in have]
    open(where + '/config.h', 'w').write('\n'.join(l for l in out if l) + '\n')
    kc = read(linux + '/include/linux/kconfig.h')
    assert '#include <generated/autoconf.h>' in kc
    open(KERNEL + '/include/graft/kconfig.h', 'w').write(kc.replace('#include <generated/autoconf.h>', '#include <graft/config.h>'))
    print('settings for Linux', version(linux), 'written to', where)


def family_of(folder):
    """"net", or "bt+usb+net" for a driver of several families: the first one's settings count"""
    m = re.search(r'\bFAMILY[ \t]+"?([\w; \t-]+)', read(f'{GRAFT}/{folder}/CMakeLists.txt'))
    return '+'.join(w for w in re.split(r'[; \t]+', m[1]) if w and w not in ('SOURCES', 'LINUX')) if m else ''


def folders_of(folder, linux):
    """The driver's own folders for headers, after the word FOLDERS"""
    m = re.search(r'\bFOLDERS\s+((?:drivers/[\w/.-]+\s+)+)', read(f'{GRAFT}/{folder}/CMakeLists.txt'))
    return [f'-I{linux}/{d}' for d in m[1].split()] if m else []


def common_without(names):
    """The common files of Linux's and of our own that remain in these families, and what the families add"""
    more = [l for n in names for l in lines(f'{KERNEL}/families/{n}/files.txt')]
    out = tuple(l.split()[1] for l in more if l.startswith('without '))
    keep = [f for f in lines(KERNEL + '/files.txt') + [f'OWN/{n}.c' for n in own()] if not f.startswith(out or '?')]
    keep += [l for l in more if not l.startswith('without ')]
    mine = [f'OWN/families/{n}/{f}' for n in names for f in sorted(os.listdir(f'{KERNEL}/families/{n}')) if f.endswith('.c')]
    return keep + [f for f in mine if not f.startswith(out or '?')]


def driver_files():
    """Linux files that our drivers' CMakeLists.txt name, by driver folder"""
    r = {}
    for d in sorted(os.listdir(GRAFT)):
        p = f'{GRAFT}/{d}/CMakeLists.txt'
        if os.path.exists(p) and d != 'e100':  # e100 still uses the older translator, built by CMake alone
            r[d] = re.findall(r'\b(?:drivers|lib|net|sound)/\S+\.c\b', read(p))
    return r


def what_linux_builds(linux): return subprocess.run(['make', '-C', linux, '-n', 'V=1', 'drivers/gpu/drm/'], capture_output=True, text=True).stdout


def big_plan(linux, maker):
    """One card maker's files and the shared ones they bring, each with the extra flags that Linux's own build gives it"""
    fam = BIG[maker][2]
    if fam and not os.path.exists(f'{WORK}/make-{fam}.txt'): sys.exit('new-linux.py settings LINUX comes first')
    out = read(f'{WORK}/make-{fam}.txt') if fam else what_linux_builds(linux)
    core = set(lines(KERNEL + '/files.txt'))
    others = tuple(d for k, (d, _, _) in BIG.items() if k != maker)
    plan = {}
    for m in re.finditer(r'^.*\bgcc (-Wp.*?) -c -o (\S+\.o) (\S+\.c)\b', out, re.M):
        src = os.path.normpath(m[3])
        if src in core or not src.startswith('drivers/gpu/drm/') or '/tiny/' in src or '/drm/virtio/' in src or '/drm/qxl/' in src: continue
        if m[2].startswith(others): continue  # xe borrows i915's screen files, so where the result goes decides
        if src in SKIP: continue
        flags = []
        for x in m[1].replace('-I ', '-I').split():
            if x.startswith('-I') and 'drivers/' in x: flags.append('-I' + os.path.normpath(os.path.join(linux, x[2:])))
            elif x.startswith('-D') and 'KBUILD' not in x and x != '-D__KERNEL__' and x != '-DMODULE' and 'CONFIG' not in x: flags.append(x)
            elif x in ('-mhard-float', '-msse', '-msse2', '-mfpmath=sse', '-mpreferred-stack-boundary=4', '-mstack-alignment=16'): flags.append(x)
        plan[src] = flags
    first = f'{KERNEL}/families/{fam}/first.h'
    if fam and os.path.exists(first): plan = {f: ['-include', first] + x for f, x in plan.items()}
    return plan


def cmake_list(name):
    m = re.search(r'\bset\(%s\b(.*?)\)' % name, read(GRAFT + '/CMakeLists.txt'), re.S)
    return m[1]


def base_flags(linux):
    first = [f for f in cmake_list('GRAFT_LINUX_FLAGS').split() if not f.endswith('hidden.h') and f != '-include']
    m = re.search(r'list\(APPEND GRAFT_KERNEL_FLAGS(.*?)\)', read(GRAFT + '/CMakeLists.txt'), re.S)[1]
    m = m.replace('${GRAFT_DIR}/kernel/generated/arch', linux + '/arch/x86/include').replace('${GRAFT_DIR}/kernel/generated', linux)
    m = m.replace('${GRAFT_LINUX}', linux).replace('${GRAFT_DIR}', GRAFT)
    return first + m.split()


def objname(src): return WORK + '/o/' + src[:-2].replace('/', '_').replace(':', '__').replace('+', '_') + '.o'  # "net:lib/x.c" is lib/x.c for the family net


def everything(linux, maker):
    plan = {f: [] for f in lines(KERNEL + '/files.txt')}
    if maker and BIG[maker][2]:  # this one has settings of its own, so all of it is compiled with those
        fam = BIG[maker][2]
        plan = {f'{fam}:{f}': [] for f in common_without([fam])}
        plan.update({f'{fam}:{f}': flags for f, flags in big_plan(linux, maker).items()})
        its = next((x for f, x in plan.items() if '/' + maker + '/' in f and x), [])  # what we wrote for this driver alone may use its headers
        plan.update({f'{fam}:{f}': its if f.startswith('OWN/') or '/i915/' in f else [] for f in lines(KERNEL + BIG[maker][1])})
        return plan
    for d, fs in driver_files().items(): plan.update({(family_of(d) + ':' if family_of(d) else '') + f: folders_of(d, linux) for f in fs})
    if maker:
        plan.update(big_plan(linux, maker))
        its = next((x for f, x in plan.items() if '/' + maker + '/' in f and x), [])
        plan.update({f: its if f.startswith('OWN/') else [] for f in lines(KERNEL + BIG[maker][1])})
    plan.update({f'OWN/{n}.c': [] for n in own()})
    alone = {f for f in families() if os.path.exists(f'{KERNEL}/families/{f}/settings.txt')}
    for fam in alone | {family_of(d) for d in driver_files()} - {''}:
        plan.update({f'{fam}:{f}': [] for f in common_without(fam.split('+'))})
    if '--family' in sys.argv:
        fam = sys.argv[sys.argv.index('--family') + 1]
        plan = {k: v for k, v in plan.items() if k.startswith(fam + ':')}
    return plan


def compile_all(linux, words, maker):
    os.makedirs(WORK + '/o', exist_ok=True)
    plan = everything(linux, maker)
    json.dump(plan, open(WORK + '/plan.json', 'w'))
    base = base_flags(linux)

    def one(whole):
        fam, src = whole.split(':') if ':' in whole else ('', whole)
        extra = [f'-I{KERNEL}/families/{f}/include' for f in fam.split('+')] if fam else []
        path = src.replace('OWN/', KERNEL + '/') if src.startswith('OWN/') else linux + '/' + src
        if not os.path.exists(path): return whole, ['this file is gone in this Linux version']
        m = os.path.basename(src)[:-2].replace('-', '_')
        o = objname(whole)
        # these drivers warn by the thousand under our flags, none of it new to Linux
        r = subprocess.run(['/usr/bin/gcc'] + extra + base + (['-Wno-all'] if any(d in src for d, _, _ in BIG.values()) else []) + plan[whole] +
                           ['-I' + os.path.dirname(path), '-I' + linux, f'-DGRAFT_FILE_{m}', f'-DKBUILD_MODNAME="{m}"', f'-DKBUILD_BASENAME="{m}"',
                            f'-DKBUILD_MODFILE="{m}"', f'-D__KBUILD_MODNAME=kmod_{m}', '-MD', '-c', path, '-o', o],
                           capture_output=True, text=True)
        if r.returncode and os.path.exists(o): os.remove(o)
        return whole, [l for l in r.stderr.split('\n') if 'error:' in l] or ['?'] if r.returncode else []

    todo = [s for s in plan if not words or any(w in s for w in words)]
    bad = 0
    kinds = collections.Counter()
    with ThreadPoolExecutor(CPUS) as pool, open(WORK + '/errors.txt', 'w') as log:
        for src, err in pool.map(one, todo):
            if not err: continue
            bad += 1
            log.write(f'=== {src}\n' + '\n'.join(err) + '\n')
            for e in set(re.sub(r'^.*?error: ', '', e) for e in err): kinds[e] += 1
    print(f'{len(todo)} files, {bad} do not compile (details: {WORK}/errors.txt)')
    for k, n in kinds.most_common(25): print(f'  {n:4} files: {k[:170]}')
    return bad


def missing(linux):
    plan = json.load(open(WORK + '/plan.json'))
    objs = [objname(s) for s in plan if os.path.exists(objname(s))]
    defined, asked = set(), collections.defaultdict(set)
    out = subprocess.run(['nm', '-A', '-g'] + objs, capture_output=True, text=True).stdout
    for l in out.split('\n'):
        p = l.split()
        if len(p) < 2: continue
        if p[-2] == 'U': asked[p[-1]].add(os.path.basename(p[0].split(':')[0])[:-2])
        else: defined.add(p[-1])
    words = sorted(w for w in asked if w not in defined and not w.startswith(('host_', 'graft_section', '__initcall', '__exitcall')))
    where = collections.defaultdict(list)
    if words:
        r = subprocess.run(['grep', '-rnE', '--include=*.c', r'^\s*(EXPORT_(PER_CPU_)?SYMBOL\w*|EXPORT_SYMBOL_FOR\w*)\(\w+', linux] , capture_output=True, text=True).stdout
        for m in re.finditer(r'^(\S+?):\d+:\s*EXPORT\w+\((\w+)', r, re.M):
            f = m[1].replace(linux + '/', '')
            if not f.startswith(('arch/', 'tools/', 'rust/')) or f.startswith('arch/x86/'): where[m[2]].append(f)
    print(len(words), 'words missing')
    for w in words: print(f"  {w:42} {','.join(where[w][:2]) or '-':44} asked by {', '.join(sorted(asked[w])[:3])}{' ...' if len(asked[w]) > 3 else ''}")


def join(linux, out):
    """A big driver as one Windows object file, from what "try --with-..." compiled"""
    plan = json.load(open(WORK + '/plan.json'))
    tiny = {f for fs in driver_files().values() for f in fs}
    whole_family = all(':' in s for s in plan)  # Intel's drivers are compiled with their family's settings throughout
    objs = [objname(s) for s in plan if s not in tiny and (whole_family or ':' not in s)]  # otherwise not the families' own copies
    whole = WORK + '/big.o'
    if subprocess.run(['/usr/bin/ld', '-r', '-T', KERNEL + '/linux.lds', '-o', whole] + objs).returncode: sys.exit('could not join them')
    subprocess.run([sys.executable, GRAFT + '/tools/elf2coff.py', '--border', 'host_', '--entry', 'kpi_', whole, out], check=True)
    print(f'{len(objs)} files joined: {os.path.getsize(out) >> 20} MB')


def take(linux):
    if '--family' in sys.argv: sys.exit('take always takes the files of every driver, so leave --family away')
    dest = GRAFT + '/linux'
    need = {'COPYING', 'include/linux/compiler-version.h'}
    plan = json.load(open(WORK + '/plan.json'))
    ours = set(everything(linux, None))
    if ours - set(plan): sys.exit('compile everything first: new-linux.py try LINUX, without --family and without words')
    big_only = lambda s: s not in ours
    keep_big = maker_asked()
    gen = set()
    for src in plan:
        if big_only(src) and not keep_big: continue
        for f in re.split(r'[\s\\]+', read(objname(src)[:-2] + '.d')):
            f = os.path.normpath(f)
            if not f.startswith(linux + '/'): continue
            f = f[len(linux) + 1:]
            (gen if '/generated/' in f else need).add(f)
    # the older translator's drivers: whatever they include, found by CMake's own list of folders
    for src in re.findall(r'\bdrivers/\S+\.c\b', read(GRAFT + '/e100/CMakeLists.txt')):
        r = subprocess.run(['/usr/bin/gcc', '-M', '-include', GRAFT + '/include/graft/hidden.h', '-I' + GRAFT + '/include', '-I' + linux + '/include/uapi', '-I' + linux + '/include',
                            '-D__KERNEL__', '-DKBUILD_MODNAME="x"', linux + '/' + src], capture_output=True, text=True, check=True).stdout
        need |= {os.path.normpath(f)[len(linux) + 1:] for f in re.split(r'[\s\\]+', r) if f.startswith(linux + '/')}
    r = subprocess.run(['/usr/bin/gcc', '-M', '-include', GRAFT + '/include/graft/hidden.h', '-I' + GRAFT + '/include', '-I' + linux + '/include/uapi', '-I' + linux + '/include',
                        '-D__KERNEL__', '-DKBUILD_MODNAME="x"', GRAFT + '/core/linuxkpi.c'], capture_output=True, text=True, check=True).stdout
    need |= {os.path.normpath(f)[len(linux) + 1:] for f in re.split(r'[\s\\]+', r) if f.startswith(linux + '/')}
    for f in list(need):  # the licences that those files name
        for lic in re.findall(r'SPDX-License-Identifier:\s*(.*)', read_any(linux + '/' + f)[:400]):
            for w in re.findall(r'[\w.+-]+', lic):
                for d in ('preferred', 'dual', 'exceptions', 'deprecated'):
                    n = w.replace('-only', '').replace('-or-later', '').rstrip('+')
                    for c in (w, n):
                        if os.path.exists(f'{linux}/LICENSES/{d}/{c}'): need.add(f'LICENSES/{d}/{c}')
    shutil.rmtree(dest, ignore_errors=True)
    sums = []
    for f in sorted(need):
        os.makedirs(os.path.dirname(f'{dest}/{f}'), exist_ok=True)
        shutil.copyfile(f'{linux}/{f}', f'{dest}/{f}')
        sums.append(hashlib.sha256(open(f'{dest}/{f}', 'rb').read()).hexdigest() + '  ./' + f)
    open(dest + '/SHA256SUMS', 'w').write('\n'.join(sums) + '\n')
    open(dest + '/VERSION', 'w').write(version(linux) + '\n')
    shutil.rmtree(KERNEL + '/generated', ignore_errors=True)
    for f in sorted(gen):
        t = f.replace('arch/x86/include/generated/', 'arch/generated/')
        t = f'{KERNEL}/generated/{t}'
        os.makedirs(os.path.dirname(t), exist_ok=True)
        shutil.copyfile(f'{linux}/{f}', t)
    print(f'took {len(sums)} files of Linux {version(linux)}, and {len(gen)} that its build makes')


def maker_asked():
    return next((k for k in BIG if '--with-' + k in sys.argv), None)


def read_any(p): return open(p, encoding='utf-8', errors='replace').read()


if __name__ == '__main__':
    a = [x for i, x in enumerate(sys.argv[1:]) if not x.startswith('--') and sys.argv[i] != '--family']
    if len(a) < 2 or a[0] not in ('settings', 'try', 'words', 'join', 'take') or (a[0] == 'join') != (len(a) == 3) and a[0] != 'try': sys.exit(__doc__)
    linux = os.path.abspath(a[1])
    if a[0] == 'settings': settings(linux)
    elif a[0] == 'join': join(linux, os.path.abspath(a[2]))
    elif a[0] == 'try': sys.exit(compile_all(linux, a[2:], maker_asked()) and 1)
    elif a[0] == 'words': missing(linux)
    else: take(linux)
