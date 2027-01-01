#!/usr/bin/env python3
"""The picture behind Setup. Run it here: python3 make_setup.py

Moon Glass' night, out of focus and darker, so that the Setup window in front of it is what one sees.
The left part is the darkest: Setup writes its steps there itself, so that every language fits.
On narrower screens keep the left edge and cut off the right one, never the middle.
"""
import numpy as np
from PIL import Image, ImageFilter
from pathlib import Path

here = Path(__file__).parent
W, H = 1920, 1080
night = Image.open(here.parent / 'wallpaper' / 'Midnight Rune.bmp').convert('RGB').resize((W, H), Image.LANCZOS)
a = np.asarray(night, float)
x0, x1, y0, y1 = 1380, 1710, 80, 370                      # the paw of stars would only be a smudge: sky from beside it
m = Image.new('L', (W, H)); m.paste(255, (x0 + 30, y0 + 30, x1 - 30, y1 - 30))
m = np.asarray(m.filter(ImageFilter.GaussianBlur(14)), float)[..., None] / 255
side = a.copy(); side[:, x0:x1] = a[:, 2 * x0 - x1:x0][:, ::-1]
night = Image.fromarray((a * (1 - m) + side * m).round().astype('uint8'))
soft = np.asarray(night.filter(ImageFilter.GaussianBlur(9)), float) / 255
u, v = np.meshgrid(np.linspace(0, 1, W), np.linspace(0, 1, H))
tint = np.array([20, 9, 52]) / 255
left = 1 / (1 + np.exp((u - .235) / .035))             # the steps stand here
edge = np.clip((np.hypot((u - .6) / .75, (v - .5) / .8) - .55) / .6, 0, 1)
dark = np.clip(.40 + .40 * left + .28 * edge, 0, .86)[..., None]
a = soft * (1 - dark) + tint * dark
a += np.random.default_rng(7).normal(0, .0035, (H, W, 1))  # against stripes in the soft parts
Image.fromarray((a.clip(0, 1) * 255).round().astype('uint8')).save(here / 'background.jpg', quality=92, subsampling=0)

# What Setup shows while it copies, one after the other: 1100 x 440, the lower quarter fades into the window
for i, name in enumerate(('Sunny Hills', 'Clockwork Cabin', 'Rainy Window', 'Deep Blue'), 1):
    im = Image.open(here.parent / 'wallpaper' / f'{name}.jpg').convert('RGB').resize((1100, 619), Image.LANCZOS)
    im.crop((0, 90, 1100, 530)).save(here / f'slide{i}.jpg', quality=90)
