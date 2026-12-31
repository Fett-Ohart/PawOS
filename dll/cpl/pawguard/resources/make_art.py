"""Turns the 3D icons into the raw pictures the guard's window uses.

python3 make_art.py <folder with moon_*.png>
Each .bin: width and height as 16 bit numbers, then blue, green, red, alpha (already multiplied), top row first.
"""
import struct
import sys

import numpy as np
from PIL import Image

PICTURES = [('shield', 'shield_big', 96), ('shield', 'shield', 44), ('web', 'net', 46), ('docs', 'scan', 46),
            ('help', 'dog', 46), ('help', 'dog_small', 38), ('games', 'app', 40)]

for source, name, size in PICTURES:
    image = Image.open(f'{sys.argv[1]}/moon_{source}.png').convert('RGBA')
    image.thumbnail((size, size), Image.LANCZOS)
    a = np.asarray(image).astype(np.uint32)
    rgb = (a[..., :3] * a[..., 3:] + 127) // 255
    out = np.dstack([rgb[..., 2], rgb[..., 1], rgb[..., 0], a[..., 3]]).astype(np.uint8)
    with open(f'{name}.bin', 'wb') as f:
        f.write(struct.pack('<HH', image.width, image.height) + out.tobytes())
