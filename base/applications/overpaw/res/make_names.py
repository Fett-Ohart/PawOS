#!/usr/bin/env python3
"""Makes names.h: what people call the graphics cards, from the public list https://pci-ids.ucw.cz (pci.ids).
   python3 make_names.py pci.ids > ../names.h"""
import re, sys

GOOD = {"10de": r"GeForce|Quadro|RTX|GTX|TITAN|Tesla|NVS|GRID|\bT\d{3,4}\b",
        "1002": r"Radeon|FirePro|FireGL|Instinct|FireStream", "8086": r"Graphics|\bArc\b|Iris"}
MAKER = {"10de": "NVIDIA", "1002": "AMD", "8086": "Intel"}
# AMD's graphics inside the processor. Intel's sits on bus 0, NVIDIA has none in a PC.
INSIDE = ("Wrestler|Sumo|SuperSumo|Trinity|Richland|Kaveri|Kabini|Temash|Mullins|Beema|Carrizo|Wani|Stoney|Bristol|Raven|Picasso|"
          "Renoir|Lucienne|Cezanne|Barcelo|Dali|Pollock|Rembrandt|Mendocino|Phoenix|HawkPoint|Hawk Point|Raphael|Granite Ridge|"
          "Dragon Range|Strix|Krackan|Van Gogh|VanGogh|Mero|Sephiroth")

def clean(vendor, name):
    found = re.findall(r"\[([^\]]+)\]", name)
    name = found[-1] if found else name
    if not re.search(GOOD[vendor], name) or re.search("Audio|Controller|USB|Bridge|Root|Engineering|Host", name):
        return None
    name = re.sub(r"^(Intel|AMD|NVIDIA)\s+", "", name)
    if re.search(r"Radeon Vega Series|Radeon Graphics / ", name):
        name = name.split(" / ")[0]
    name = re.sub(r" (Mobile|Max-Q)( / (Mobile|Max-Q))*( Refresh)?$", "", name)
    if "Integrated Graphics" in name:
        name = "Graphics"
    return name.replace(" Series", "").strip()

out, vendor = [], None
for line in open(sys.argv[1], encoding="utf-8"):
    if line.startswith("C "):
        break
    if re.match(r"[0-9a-f]{4}  ", line):
        vendor = line[:4]
    m = re.match(r"\t([0-9a-f]{4})  (.*)", line)
    if m and vendor in GOOD:
        name = clean(vendor, m[2])
        if name:
            name = f"{MAKER[vendor]} {name}"[:62].encode("ascii", "ignore").decode().replace('"', "")
            out.append((int(vendor, 16), int(m[1], 16), vendor == "1002" and bool(re.search(r"\b(%s)" % INSIDE, m[2])), name))
out.sort()
print("""/*
 * PROJECT:     Overpaw, the graphics card control center of PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What people call the graphics cards. Made by res/make_names.py, don't change it by hand
 * COPYRIGHT:   The list of PCI IDs: Martin Mares and Albert Pool (https://pci-ids.ucw.cz)
 */
static const struct { unsigned short vendor, device; unsigned char inside; const char *name; } CardNames[] =
{""")
for v, d, i, n in out:
    print('    {0x%04x, 0x%04x, %d, "%s"},' % (v, d, i, n))
print("};")
