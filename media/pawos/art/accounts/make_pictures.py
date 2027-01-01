#!/usr/bin/env python3
"""Draws the twelve account pictures of PawOS and writes them where the "User Accounts" window takes them from.
Everything here is our own drawing. Needs Pillow and Chromium (its path in CHROMIUM).  ./make_pictures.py [sheet.png]"""
import os, subprocess, sys, tempfile
from PIL import Image
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, '../../../../dll/cpl/usrmgr/resources')
SIZE = 160

def paw(c, x=80, y=86, k=1):
    return f'<g transform="translate({x},{y}) scale({k})" fill="{c}"><path d="M0-6C17-6 33 13 33 27c0 12-13 14-33 10-20 4-33 2-33-10C-33 13-17-6 0-6z"/><ellipse cx="-33" cy="-7" rx="10" ry="14" transform="rotate(-24 -33 -7)"/><ellipse cx="-13" cy="-28" rx="11" ry="16" transform="rotate(-7 -13 -28)"/><ellipse cx="13" cy="-28" rx="11" ry="16" transform="rotate(7 13 -28)"/><ellipse cx="33" cy="-7" rx="10" ry="14" transform="rotate(24 33 -7)"/></g>'
def eyes(dx, y, r=6, c='#241a3a'):
    return ''.join(f'<circle cx="{80+s*dx}" cy="{y}" r="{r}" fill="{c}"/><circle cx="{80+s*dx+2}" cy="{y-2}" r="{r/3}" fill="#fff"/>' for s in (-1, 1))
MOUTH = '<path d="M80 {0}v7m-11 1c3 7 11 6 11-1c0 7 8 8 11 1" fill="none" stroke="#241a3a" stroke-width="3" stroke-linecap="round"/>'

PICTURES = [
 # paw
 ('#7a5cff', '#2b1a6e', paw('#fff', k=1.35)),
 # fox
 ('#5fd4c4', '#1c6f86', '<path d="M34 34l30 22H96l30-22c7 28 8 52-6 72-10 14-26 24-40 30-14-6-30-16-40-30C26 86 27 62 34 34z" fill="#f28a3a"/><path d="M42 48l14 12-10 13zM118 48l-14 12 10 13z" fill="#5a2a2a"/><path d="M31 82c16-2 34 4 49 34 15-30 33-36 49-34-2 32-28 46-49 54-21-8-47-22-49-54z" fill="#fff3e4"/>'+eyes(22,86)+'<ellipse cx="80" cy="117" rx="9" ry="7" fill="#241a3a"/>'),
 # cat
 ('#ffc65c', '#e5743d', '<path d="M36 30l30 20h28l30-20c6 26 8 44 4 60-6 24-28 38-48 38S38 114 32 90c-4-16-2-34 4-60z" fill="#4b4664"/><path d="M44 45l14 10-11 10zM116 45l-14 10 11 10z" fill="#ff9fb8"/><circle cx="58" cy="82" r="11" fill="#c9f26b"/><circle cx="102" cy="82" r="11" fill="#c9f26b"/><ellipse cx="58" cy="82" rx="4" ry="9" fill="#1b1530"/><ellipse cx="102" cy="82" rx="4" ry="9" fill="#1b1530"/><path d="M73 98h14l-7 8z" fill="#ff9fb8"/><path d="M80 106v5m-11 1c3 6 11 5 11-1c0 6 8 7 11 1M24 94l24 5M22 108l26-1M136 94l-24 5M138 108l-26-1" fill="none" stroke="#e9e4ff" stroke-width="2.6" stroke-linecap="round"/>'),
 # dog
 ('#8fd0ff', '#3b6fd6', '<ellipse cx="80" cy="84" rx="44" ry="46" fill="#e9b777"/><path d="M42 48c-20 2-26 30-20 58 10 6 22-4 24-20zM118 48c20 2 26 30 20 58-10 6-22-4-24-20z" fill="#8b5530"/><ellipse cx="80" cy="106" rx="26" ry="21" fill="#fff0d9"/>'+eyes(19,80)+'<ellipse cx="80" cy="96" rx="11" ry="8" fill="#241a3a"/>'+MOUTH.format(103)+'<path d="M72 114h16v9c0 11-16 11-16 0z" fill="#ff7f95"/>'),
 # moon
 ('#3a2f8f', '#120c38', '<path d="M100 28a52 52 0 1 0 28 74A46 46 0 0 1 100 28z" fill="#ffe9a8"/>'+''.join(f'<path transform="translate({x},{y}) scale({k})" d="M0-10L3-3 10 0 3 3 0 10-3 3-10 0-3-3z" fill="#fff"/>' for x,y,k in ((116,46,1.1),(132,76,.7),(38,32,.7),(108,72,.55)))),
 # mountains
 ('#ffb48f', '#7b4bb8', '<circle cx="110" cy="50" r="18" fill="#fff1c4"/><path d="M-5 130L52 48l60 90z" fill="#4c3a8c"/><path d="M52 48l19 28-10 6-9-7-9 8-9-9z" fill="#fff"/><path d="M50 145l56-68 60 72z" fill="#33276b"/><path d="M106 77l15 18-8 5-7-6-8 6-6-6z" fill="#fff"/><path d="M0 128q40-18 80-4t80-6v42H0z" fill="#221a4d"/>'),
 # rocket
 ('#43b7e8', '#1b2f7a', '<g transform="rotate(35 80 80)"><path d="M66 118q14 34 28 0z" fill="#ffb62e"/><path d="M56 82l-20 26 24 6zM104 82l20 26-24 6z" fill="#e8436d"/><path d="M80 18c22 20 28 52 22 98H58c-6-46 0-78 22-98z" fill="#f6f4ff"/><path d="M80 18c9 8 15 18 19 29H61c4-11 10-21 19-29z" fill="#e8436d"/><circle cx="80" cy="70" r="12" fill="#3a57c9"/><circle cx="80" cy="70" r="7" fill="#9fe0ff"/></g><circle cx="30" cy="36" r="3" fill="#fff"/><circle cx="132" cy="122" r="3" fill="#fff"/><circle cx="34" cy="78" r="2" fill="#fff"/>'),
 # flower
 ('#b7e68a', '#3f9a5c', '<path d="M80 90v60" stroke="#22643a" stroke-width="7"/><path d="M80 134c16-18 32-16 38-14-4 14-20 22-38 14z" fill="#22643a"/>'+''.join(f'<ellipse cx="80" cy="42" rx="15" ry="23" fill="{"#ff7fb6" if i%2 else "#ff9ccb"}" transform="rotate({i*45} 80 70)"/>' for i in range(8))+'<circle cx="80" cy="70" r="16" fill="#ffd24d"/>'),
 # robot
 ('#c9cfe8', '#66709e', '<path d="M80 38V24" stroke="#39406b" stroke-width="5"/><circle cx="80" cy="21" r="7" fill="#ff6b81"/><rect x="22" y="70" width="12" height="28" rx="6" fill="#39406b"/><rect x="126" y="70" width="12" height="28" rx="6" fill="#39406b"/><rect x="32" y="38" width="96" height="88" rx="22" fill="#f7f8ff"/><rect x="44" y="56" width="72" height="36" rx="16" fill="#232a52"/><circle cx="64" cy="74" r="8" fill="#5ff0e0"/><circle cx="96" cy="74" r="8" fill="#5ff0e0"/><path d="M62 106h36" stroke="#39406b" stroke-width="6" stroke-linecap="round" stroke-dasharray="1 11"/>'),
 # controller
 ('#ff8fb3', '#8a2f8f', '<path d="M50 50h60c26 0 36 34 36 54 0 18-18 22-28 8l-9-12H51l-9 12c-10 14-28 10-28-8 0-20 10-54 36-54z" fill="#fff"/><path d="M46 66v22M35 77h22" stroke="#4b2a6b" stroke-width="8" stroke-linecap="round"/><circle cx="112" cy="67" r="6" fill="#3fd0c0"/><circle cx="112" cy="87" r="6" fill="#ff6b81"/><circle cx="102" cy="77" r="6" fill="#ffc24a"/><circle cx="122" cy="77" r="6" fill="#6f8bff"/>'),
 # guitar
 ('#ffd98a', '#c25a3a', '<g transform="rotate(40 80 80)"><rect x="74" y="4" width="12" height="80" fill="#5a3322"/><rect x="69" y="-6" width="22" height="20" rx="4" fill="#3a2016"/><path d="M80 70c20 0 24 14 20 24s14 18 8 36c-6 16-50 16-56 0-6-18 12-26 8-36s0-24 20-24z" fill="#d9772f"/><circle cx="80" cy="104" r="11" fill="#3a2016"/><path d="M77 6v124M83 6v124" stroke="#fff4dc" stroke-width="1.5"/><rect x="68" y="126" width="24" height="5" fill="#3a2016"/></g>'),
 # fish
 ('#7fe3ff', '#1a62b8', '<path d="M112 80c16-18 26-22 36-22-6 16-6 28 0 44-10 0-20-4-36-22z" fill="#ff9a3d"/><path d="M18 80c14-32 70-46 102 0-32 46-88 32-102 0z" fill="#ffb347"/><path d="M62 53c9 16 9 38 0 54M86 53c8 16 8 38 0 54" stroke="#fff" stroke-width="8" fill="none"/><circle cx="42" cy="74" r="7" fill="#fff"/><circle cx="41" cy="74" r="4" fill="#241a3a"/><path d="M30 90q7 5 14 1" stroke="#a4501c" stroke-width="3" fill="none" stroke-linecap="round"/><g fill="none" stroke="#fff" stroke-width="2.5"><circle cx="22" cy="44" r="6"/><circle cx="36" cy="26" r="4"/></g>'),
]

def main():
    pics = []
    svg = ''.join(f'<svg x="{i * 160}" width="160" height="160" viewBox="0 0 160 160"><defs><linearGradient id="g{i}" x2=".35" y2="1">'
                  f'<stop stop-color="{top}"/><stop offset="1" stop-color="{bottom}"/></linearGradient></defs>'
                  f'<rect width="160" height="160" fill="url(#g{i})"/>{art}</svg>' for i, (top, bottom, art) in enumerate(PICTURES))
    width = 160 * len(PICTURES)
    with tempfile.TemporaryDirectory() as tmp:
        with open(tmp + '/a.html', 'w') as f:
            f.write(f'<body style="margin:0"><svg width="{width}" height="160" style="display:block">{svg}</svg>')
        subprocess.run([os.environ.get('CHROMIUM', 'chromium'), '--headless', '--no-sandbox', '--hide-scrollbars', '--force-device-scale-factor=3',
                        f'--window-size={width},400', f'--screenshot={tmp}/a.png', f'file://{tmp}/a.html'], check=True, stderr=subprocess.DEVNULL)
        strip = Image.open(tmp + '/a.png').convert('RGB')
    for i in range(len(PICTURES)):
        im = strip.crop((i * 480, 0, i * 480 + 480, 480)).resize((SIZE, SIZE), Image.LANCZOS)
        im.save(os.path.join(OUT, f'account{i:02d}.bmp'))
        pics.append(im)
    if len(sys.argv) > 1:
        s = Image.new('RGB', (6 * 170, 340), '#20183c')
        for i, im in enumerate(pics):
            s.paste(im, (5 + i % 6 * 170, 5 + i // 6 * 170))
        s.save(sys.argv[1])

main()
