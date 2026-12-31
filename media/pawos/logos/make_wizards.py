#!/usr/bin/env python3
"""Draws the tall picture on a wizard's first page and the small one in the corner of its other pages.

    python3 make_wizards.py [--big]     --big: only the ones for 200 and 300 percent

A strip of the Midnight Rune wallpaper with the icon that fits the wizard. Needs Python 3 with Pillow and numpy.
"""
from PIL import Image, ImageFilter
import sys
import make_logos
from make_logos import HERE, ROOT, big, save_clear

ICONS = HERE.parent / 'icons/art'
WALL = Image.open(HERE.parent / 'wallpaper/Midnight Rune.bmp').convert('RGB')

# folder: tall picture, small picture, icon
WIZARDS = {
    'base/setup/reactos/res': ('watermark', 'header', 'disc'),
    'dll/win32/newdev/resources': ('watermark', 'header', 'chip'),
    'dll/cpl/hdwwiz/resources': ('watermark', 'header', 'plug'),
    'dll/cpl/appwiz/resources': ('watermark', None, 'open'),
    'dll/shellext/zipfldr/res': ('watermark', 'header', 'folder'),
    'dll/win32/cryptui/res': ('certwatermark', 'certheader', 'key'),
}


def put(im, icon, size, x, y):
    icon = Image.open(ICONS / f'{icon}.png').convert('RGBA')
    icon = icon.crop(icon.getchannel('A').point(lambda a: 255 * (a > 8)).getbbox())
    icon.thumbnail((size, size), Image.LANCZOS)
    layer = Image.new('RGBA', im.size)
    layer.paste(icon, (x - icon.width // 2, y - icon.height // 2))
    dark = Image.new('RGBA', im.size, (12, 6, 30, 255))
    dark.putalpha(layer.getchannel('A').filter(ImageFilter.GaussianBlur(size / 14)).point(lambda a: a * 6 // 10))
    return Image.alpha_composite(Image.alpha_composite(im.convert('RGBA'), dark), layer).convert('RGB')


def main():
    for make_logos.F in (2, 3) if '--big' in sys.argv else (1, 2, 3):
        draw(make_logos.F)


def draw(F):
    for folder, (tall, small, icon) in WIZARDS.items():
        # Setup fills the screen of a new PC, the others are seldom seen: 200% is enough for them
        if F == (2 if 'setup' in folder else 3):
            continue
        folder = ROOT / folder
        size = tuple(F * v for v in Image.open(folder / f'{tall}.bmp').size)
        strip = WALL.crop((620, 0, 620 + 443, 1080)).resize((164 * F, 400 * F), Image.LANCZOS)
        im = Image.new('RGB', size, strip.getpixel((82 * F, 398 * F)))
        im.paste(strip, (0, 0))
        put(im, icon, 84 * F, 82 * F, 82 * F).save(big(folder / f'{tall}.bmp'))
        if small:
            art = Image.open(ICONS / f'{icon}.png').convert('RGBA')
            art = art.crop(art.getchannel('A').point(lambda a: 255 * (a > 8)).getbbox())
            art.thumbnail((44 * F, 44 * F), Image.LANCZOS)
            im = Image.new('RGBA', (49 * F, 49 * F))
            im.paste(art, ((49 * F - art.width) // 2, (49 * F - art.height) // 2))
            save_clear(im, big(folder / f'{small}.bmp'))
    if F == 3:
        return
    # Remote Desktop
    im = WALL.crop((300, 420, 1500, 420 + 215)).resize((390 * F, 70 * F), Image.LANCZOS)
    put(im, 'net', 54 * F, 40 * F, 35 * F).save(big(ROOT / 'base/applications/mstsc/res/header.bmp'))


main()
