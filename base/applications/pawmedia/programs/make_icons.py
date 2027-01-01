#!/usr/bin/env python3
"""Puts player.ico, reader.ico and snap.ico together from the system's own 3D pictures (media/pawos/icons/art). Needs Pillow."""
from PIL import Image, ImageDraw, ImageFont
import os

HERE = os.path.dirname(os.path.abspath(__file__))
PAWOS = os.path.join(HERE, '../../../../media/pawos')
S = 1024

def art(name):
    im = Image.open(os.path.join(PAWOS, 'icons/art', name + '.png')).convert('RGBA')
    im = im.crop(im.getbbox())
    f = (S - 40) / max(im.size)
    im = im.resize((round(im.width * f), round(im.height * f)), Image.LANCZOS)
    out = Image.new('RGBA', (S, S))
    out.alpha_composite(im, ((S - im.width) // 2, (S - im.height) // 2))
    return out

def reader():
    im = art('page')
    tag = Image.new('RGBA', (S, S))
    d = ImageDraw.Draw(tag)
    d.rounded_rectangle((120, 590, 904, 890), 80, (176, 30, 92, 255))
    d.rounded_rectangle((120, 574, 904, 868), 80, (255, 70, 145, 255))
    font = ImageFont.truetype(os.path.join(PAWOS, 'fonts/nunitobd.ttf'), 300)
    d.text((512, 716), 'PDF', (255, 255, 255, 255), font, 'mm')
    im.alpha_composite(tag.rotate(-3, Image.BICUBIC, center=(512, 720)))
    return im

for name, im in (('player', art('film')), ('reader', reader()), ('snap', art('camera'))):
    im.resize((256, 256), Image.LANCZOS).save(os.path.join(HERE, name + '.ico'),
        sizes=[(s, s) for s in (16, 24, 32, 48, 64, 128, 256)], bitmap_format='bmp')
