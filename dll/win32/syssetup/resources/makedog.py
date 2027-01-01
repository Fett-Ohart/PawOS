#!/usr/bin/env python3
"""Makes the guard dog for Setup: python3 makedog.py <media/pawos/icons>

The last frame of the moving dog, where it sits. Blue, green, red, alpha (already multiplied), top row first."""
import sys

from PIL import Image

for size in (64, 96, 128, 192):
    strip = Image.open(f'{sys.argv[1]}/moving/dogsits-{size}.png').convert('RGBA')
    frame = strip.crop((strip.width - size, 0, strip.width, size)).convert('RGBa')
    red, green, blue, alpha = frame.split()
    with open(f'dog{size}.bin', 'wb') as file:
        file.write(Image.merge('CMYK', (blue, green, red, alpha)).tobytes())
