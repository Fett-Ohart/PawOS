#!/usr/bin/env python3
"""Draws the tall picture on a wizard's first page and the small one in the corner of its other pages.

    python3 make_wizards.py

A strip of the Midnight Rune wallpaper with the icon that fits the wizard. Needs Python 3 with Pillow and numpy.
"""
from PIL import Image, ImageFilter
from make_logos import HERE, ROOT, save_clear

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
    for folder, (tall, small, icon) in WIZARDS.items():
        folder = ROOT / folder
        size = Image.open(folder / f'{tall}.bmp').size
        strip = WALL.crop((620, 0, 620 + 443, 1080)).resize((164, 400), Image.LANCZOS)
        im = Image.new('RGB', size, strip.getpixel((82, 398)))
        im.paste(strip, (0, 0))
        put(im, icon, 84, 82, 82).save(folder / f'{tall}.bmp')
        if small:
            art = Image.open(ICONS / f'{icon}.png').convert('RGBA')
            art = art.crop(art.getchannel('A').point(lambda a: 255 * (a > 8)).getbbox())
            art.thumbnail((44, 44), Image.LANCZOS)
            im = Image.new('RGBA', (49, 49))
            im.paste(art, ((49 - art.width) // 2, (49 - art.height) // 2))
            save_clear(im, folder / f'{small}.bmp')
    # Remote Desktop
    im = WALL.crop((300, 420, 1500, 420 + 215)).resize((390, 70), Image.LANCZOS)
    put(im, 'net', 54, 40, 35).save(ROOT / 'base/applications/mstsc/res/header.bmp')


main()
