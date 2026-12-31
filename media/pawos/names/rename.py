#!/usr/bin/env python3
"""Says PawOS instead of ReactOS in the texts that people see.

    python3 rename.py           changes the files
    python3 rename.py --check   only lists what it would change

Run it again after taking over new work from ReactOS: it leaves alone what it already did.
It only touches English texts and shared settings. Copyright notices, credits, licenses, links to
reactos.org, registry keys, folders and file names stay as they are.
"""
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
CHECK = '--check' in sys.argv

# a line with one of these is a credit or a notice
CREDIT = re.compile(r'copyright|\(c\)|ReactOS (Team|Project|Deutschland)|GPL|licensed|like to acknowledg|brought to you|Built on ReactOS|'
                    r'\bported|adaptation|special for|written by|trademark|reactos\.org|Web Site|shoulders|FreeSoftware|'
                    r'Authors?\b|developers', re.I)
# the name as part of a key, a path, a file name or a signature
KEY = r'(?:(?<![\\/$_.\w])|(?<=[^\\]\\n))ReactOS(?![\\/$_\w]|\.\w)'
STRING = re.compile(r'"(?:[^"\\\n]|\\.|"")*"')

# files with texts in code: only the lines that match the pattern after the name
CODE = {
    'base/setup/lib/bootsup.c': r'FriendlyName|OsName|L"\\"ReactOS',
    'base/setup/lib/utils/bldrsup.c': r'TitleText',
    'base/setup/usetup/usetup.c': r'PopupError|installing ReactOS|install ReactOS',
    'base/setup/usetup/cmdcons.c': r'Recovery Console',
    'base/setup/reactos/reactos.c': r'New ReactOS installation',
    'base/setup/reactos/drivepage.c': r'installing ReactOS',
    'base/setup/welcome/welcome.c': r'TEXT\("ReactOS',
    'base/system/userinit/livecd.c': r'MessageBoxW',
    'boot/freeldr/freeldr/ui/tui.c': r'previous session',
    'boot/freeldr/freeldr/custom.c': r'Enter |"ReactOS Setup"|^\s*"ReactOS",',
    'boot/freeldr/freeldr/arch/i386/pc/pchw.c': r'requires',
    'boot/freeldr/freeldr/ntldr/advopts.c': r'normally',
    'boot/freeldr/freeldr/ntldr/setupldr.c': r'Loading ReactOS Setup',
    'dll/win32/userenv/profile.c': r'could not load',
    'dll/win32/syssetup/install.c': r'"ReactOS Setup"|LiveCD',
    'win32ss/user/winsrv/consrv/console.c': r'Console->Title',
    'sdk/include/reactos/version.rc': r'STR_DESCRIPTION|PRODUCT_NAME',
    'sdk/include/psdk/ntverp.h': r'Operating System',
}
SETTINGS = ['boot/bootdata/hivecls.inf', 'boot/bootdata/hivesys.inf', 'boot/bootdata/hivesft.inf', 'boot/bootdata/hivedef.inf',
            'boot/bootdata/hivebcd.inf', 'boot/bootdata/txtsetup.sif']


def files():
    out = subprocess.run(['git', 'ls-files', '*en-US.rc', '*en-US.mc', '*en-US.h', 'media/inf/*.inf', 'ntoskrnl/*.mc', 'sdk/include/reactos/mc/*.mc'],
                         cwd=ROOT, capture_output=True, text=True, check=True).stdout.split('\n')
    return [f for f in out if f and not f.startswith('modules/rostests')]


def main():
    total = 0
    for name in sorted(set(files()) | set(CODE) | set(SETTINGS)):
        path = ROOT / name
        if not path.exists() or '/themes/' in name and 'MidnightRune' not in name:
            continue
        raw = path.read_bytes()
        enc = 'utf-16' if raw[:2] in (b'\xff\xfe', b'\xfe\xff') else 'latin-1'
        lines, n = raw.decode(enc).split('\n'), 0
        for i, line in enumerate(lines):
            if 'ReactOS' not in line and 'PawOS " KERNEL_VERSION_STR' not in line or CREDIT.search(line) or line.lstrip().startswith((';', '//', '*', '/*', '#include')):
                continue
            if name in CODE and not re.search(CODE[name], line):
                continue
            if name.endswith('.mc'):  # messages stand on their own line, without quotes
                new = re.sub(KEY, 'PawOS', line)
            elif '.rc' in name and '"' not in line and 'STRING' not in line:  # the rest of a text that goes on over lines
                new = re.sub(KEY, 'PawOS', line)
            else:
                new = STRING.sub(lambda m: re.sub(KEY, 'PawOS', re.sub(r'&ReactOS', '&PawOS', m[0])), line)
                if '.rc' in name and new == line:
                    new = re.sub(KEY, 'PawOS', line)
            new = new.replace('PawOS " KERNEL_VERSION_STR', 'PawOS " PAWOS_VERSION_STR')
            if new != line:
                n += 1
                lines[i] = new
        if n:
            total += n
            print(f'{n:4} {name}')
            if not CHECK:
                path.write_bytes('\n'.join(lines).encode(enc))
    print(total, 'lines')


if __name__ == '__main__':
    main()
