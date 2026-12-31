"""Turns the Paper Moon icons into the raw pictures the guard's window uses.

python3 make_art.py <media/pawos/icons>
Each .bin: width and height as 16 bit numbers, then blue, green, red, alpha (already multiplied), top row first.
The moving ones hold all their frames side by side, see moving/README.md there.
"""
import struct
import sys

import numpy as np
from PIL import Image

PICTURES = [('shield', 'shield', 44), ('web', 'net', 46), ('find', 'scan', 46), ('guarddog', 'dog', 46),
            ('guarddog', 'dog_small', 40), ('app', 'app', 40)]
MOVING = [('glint-96', 'glint'), ('glintdog-96', 'glint_dog'), ('dogsits-96', 'dogsits'),
          ('glint-48', 'glint_small')]


def write(image, name):
    a = np.asarray(image.convert('RGBa')).astype(np.uint8)
    with open(f'{name}.bin', 'wb') as f:
        f.write(struct.pack('<HH', image.width, image.height) + a[..., [2, 1, 0, 3]].tobytes())


for source, name, size in PICTURES:
    image = Image.open(f'{sys.argv[1]}/art/{source}.png').convert('RGBa')
    write(image.resize((size, size), Image.LANCZOS), name)
for source, name in MOVING:
    write(Image.open(f'{sys.argv[1]}/moving/{source}.png').convert('RGBa'), name)
# guard.ico is written by make_icons.py there too
sizes = (16, 20, 24, 32, 40, 48, 64, 96)
for source in ('guard', 'guarddog'):
    image = Image.open(f'{sys.argv[1]}/art/{source}.png').convert('RGBa')
    frames = [image.resize((s, s), Image.LANCZOS).convert('RGBA') for s in sizes]
    frames[-1].save(f'{source}.ico', sizes=[(s, s) for s in sizes], append_images=frames[:-1],
                    bitmap_format='bmp')
