#!/usr/bin/env python3
"""Draws the paw for the Start button and the banner beside the Start menu.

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
    # Start button paw: 22 pixels, with room to the right so the word Start stands clear of the badge
    night = np.array(boot.NIGHT, float)
    p = np.asarray(boot.paw(22, (255, 255, 255))).astype(float)
    a = ((p - night) / (255 - night)).mean(-1).clip(0, 1)
    y = np.linspace(0, 1, 22)[:, None, None]
    col = np.array((150, 255, 238)) * (1 - y) + np.array((38, 196, 178)) * y
    img, al = np.zeros((20, 31, 3)), np.zeros((20, 31))
    al[:, 1:23] = a[1:21] * 255
    img[:, 1:23] = np.repeat(col, 22, 1)[1:21]
    save32(RES / '143.bmp', img, al)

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
