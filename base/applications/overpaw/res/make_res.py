#!/usr/bin/env python3
"""Makes the pictures and fonts Overpaw carries inside it. Needs Pillow, numpy and fonttools.

make_res.py ICON-FOLDER NUNITO.TTF     (media/pawos/icons/art and media/pawos/fonts/Nunito.ttf)
"""
import os, sys
import numpy as np
from PIL import Image
from fontTools import subset
from fontTools.ttLib import TTFont
from fontTools.varLib.instancer import instantiateVariableFont

here = os.path.dirname(os.path.abspath(__file__))
# The same order as the PIC_ list in overpaw.h.
PICS = "orb games chart gear radar card computer camera key chip clock film moon shield".split()
SIZE = 80
out = b""
for name in PICS:
    im = Image.open(os.path.join(sys.argv[1], name + ".png")).convert("RGBA").resize((SIZE, SIZE), Image.LANCZOS)
    a = np.asarray(im).astype(np.uint16)
    a[..., :3] = a[..., :3] * a[..., 3:] // 255  # premultiplied, blue first
    out += a[..., [2, 1, 0, 3]].astype(np.uint8).tobytes()
open(os.path.join(here, "pics.bin"), "wb").write(out)
Image.open(os.path.join(sys.argv[1], "card.png")).convert("RGBA").save(
    os.path.join(here, "overpaw.ico"), sizes=[(16, 16), (24, 24), (32, 32), (48, 48)], bitmap_format="bmp")

for weight, style in ((500, "Regular"), (800, "Bold")):
    f = instantiateVariableFont(TTFont(sys.argv[2]), {"wght": weight})
    opt = subset.Options(layout_features=["kern"], name_IDs=["*"], hinting=False)
    s = subset.Subsetter(opt)
    s.populate(unicodes=list(range(0x20, 0x7F)) + list(range(0xA0, 0x180)) + [0x2026, 0x2019, 0x201C, 0x201D])
    s.subset(f)
    # A name of its own, so an installed Nunito and this one don't mix.
    family = "Overpaw Nunito " + style
    for r in list(f["name"].names):
        if r.nameID in (1, 16):
            r.string = family
        elif r.nameID in (2, 17):
            r.string = "Regular"
        elif r.nameID == 4:
            r.string = family
        elif r.nameID == 6:
            r.string = family.replace(" ", "")
        elif r.nameID == 25:
            f["name"].names.remove(r)
    f["OS/2"].usWeightClass = 400
    f["OS/2"].fsSelection = 0x40
    f["head"].macStyle = 0
    f.save(os.path.join(here, "nunito-%s.ttf" % style.lower()))
