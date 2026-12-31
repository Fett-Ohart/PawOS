#!/usr/bin/env python3
"""Draws the banner beside the Start menu.

    python3 make_shell.py

Needs Python 3 with Pillow and numpy.
"""
import struct, sys
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw, ImageFont, ImageChops

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / 'boot'))
import make_boot as boot  # the paw shape and the lettering

RES = HERE.parents[2] / 'base' / 'shell' / 'explorer' / 'res' / 'bmp'


def save32(path, rgb, alpha):
    a = np.dstack([np.asarray(rgb)[..., ::-1], np.asarray(alpha)])[::-1].astype('uint8')
    h, w = a.shape[:2]
    path.write_bytes(struct.pack('<2sIHHI', b'BM', 54 + a.nbytes, 0, 0, 54) +
                     struct.pack('<IiiHHIIiiII', 40, w, h, 1, 32, 0, a.nbytes, 2835, 2835, 0, 0) + a.tobytes())


def main():
    # The paw is part of each theme's Start button; this empty picture only keeps the word Start clear of it
    save32(RES / '143.bmp', np.zeros((20, 31, 3)), np.zeros((20, 31)))
    night = np.array(boot.NIGHT, float)

    # the picture beside the user's name in the Start menu: a white paw on a teal tile
    k = 4
    y = np.linspace(0, 1, 88 * k)[:, None, None]
    tile = Image.fromarray(np.repeat(np.array((52, 150, 156)) * (1 - y) + np.array((24, 88, 104)) * y, 88 * k, 1).round().astype('uint8'), 'RGB')
    shape = Image.new('L', tile.size)
    ImageDraw.Draw(shape).rounded_rectangle((0, 0, 88 * k - 1, 88 * k - 1), 14 * k, 255)
    m = np.asarray(boot.paw(66 * k, (255, 255, 255))).astype(float)
    m = Image.fromarray((((m - night) / (255 - night)).mean(-1).clip(0, 1) * 255).astype('uint8'))
    tile.paste((244, 239, 255), ((tile.width - m.width) // 2, (tile.height - m.height) // 2), m)
    ImageDraw.Draw(tile).rounded_rectangle((k, k, 87 * k, 87 * k), 13 * k, None, (120, 214, 214), 2 * k)
    save32(RES / 'pawuser.bmp', tile.resize((88, 88), Image.LANCZOS), shape.resize((88, 88), Image.LANCZOS))

    # Start menu banner, drawn lying down and then stood up
    w, h, k = 233, 21, 4
    x = np.linspace(0, 1, w)[None, :, None]
    grad = np.array((47, 30, 85)) * (1 - x) + np.array((90, 68, 136)) * x
    im = Image.fromarray(np.repeat(grad, h, 0).round().astype('uint8'), 'RGB').resize((w * k, h * k))
    d = ImageDraw.Draw(im)
    m = np.asarray(boot.paw(17 * k, (255, 255, 255))).astype(float)
    m = Image.fromarray((((m - night) / (255 - night)).mean(-1).clip(0, 1) * 255).astype('uint8'))
    im.paste(boot.TEAL, (4 * k, 2 * k), m)
    boot.word(d, 25 * k, -2 * k, 17 * k, center=False)
    im.resize((w, h), Image.LANCZOS).transpose(Image.ROTATE_90).save(RES / '158.bmp')


main()
