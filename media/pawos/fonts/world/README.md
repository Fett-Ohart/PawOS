# Letters for the rest of the world

| File | What | From | License |
|---|---|---|---|
| `notocjk.ttc` | Chinese (mainland, Taiwan, Hong Kong), Japanese, Korean | Noto Sans CJK Regular (Ubuntu's fonts-noto-cjk 20230817) | OFL 1.1 |
| `pawworld.ttf` | "Paw World": Arabic, Hebrew, Hindi, Thai and 18 more scripts | Noto Sans fonts (Ubuntu's fonts-noto-core 20201225) | OFL 1.1 |
| `pawemoji.ttf` | "Paw Emoji": all emoji, in color (paw prints in a lighter brown) | npm package @sableclient/twemoji-font 1.1.2 | pictures CC BY 4.0 (Twemoji), font Apache 2.0 |

`make_world_fonts.py` makes all three from those sources. The full licenses are in the Credits window
(`base/applications/credits/projects/`: noto-cjk, noto, twemoji).

## How a letter finds its font

1. The font that the program chose. Names that only Windows has (MS Gothic, SimSun, Malgun Gothic, Segoe UI Emoji...) lead
   to one of these files: `FontSubstitutes` in `boot/bootdata/hivesft.inf`. So a program that asks for the Windows font
   gets letters, not boxes. Mind: if somebody installs the real font, its line has to go first.
2. A letter that isn't in there comes from the fonts behind it: `win32ss/gdi/ntgdi/freetype.c`, "FontLink". First the
   CJK font of the system's language (the same character looks different in Tokyo and Beijing), then the registry's list,
   then Paw World, last Paw Emoji. An emoji followed by U+FE0F goes to Paw Emoji first.
3. Programs with DirectWrite have a list of their own: `system_fallback_config` in `dll/directx/wine/dwrite/analyzer.c`.

Colors: win32k draws COLR version 0, so the emoji are in color in every program that draws text with Windows' functions.
Not in color yet: text that GDI+ draws.
