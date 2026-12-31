# PawOS Player and Reader

`pawplay.exe` plays songs and videos, `pawread.exe` shows PDF files. Double-clicking such a file opens them
(`boot/bootdata/hivemedia.inf` says which kinds). Both draw their own buttons in the theme's colors, with the same code
as the PawOS Kit (`../pawkit/canvas.cpp`). MIDI files and audio CDs still open in the old media player.

| File (in `programs`) | What it does |
|---|---|
| `player.cpp` | The player's window: buttons, full screen, next song in the folder, messages |
| `engine.cpp` | Reading, decoding, keeping sound and picture together. The sound card is the clock |
| `h264.cpp`, `cisco.cpp` | H.264 video through Cisco's library, and fetching that library |
| `reader.cpp` | The PDF window: scrolling, zoom, find, copy, links, printing |
| `ui.h`, `draw.cpp` | The little pictures on the buttons |
| `make_icons.py` | The two program icons, from `media/pawos/icons/art` |

## Formats and patents

Everything on the disc is free of living patent pools, as far as we know: MP3, AAC, FLAC, Ogg, Opus, WAV, WMA, ALAC, APE,
WavPack, AC-3; MPEG-1, MPEG-2, MPEG-4 (DivX, Xvid), WMV 7 and 8, VP8, VP9, Theora, Motion JPEG. We went by the list Fedora
ships after its own legal review. This is not legal advice.

**H.264** (nearly every phone video) has patents until about 2030. Cisco pays the fee for everybody who gets the decoder
from Cisco itself, so it is not on the disc and must never be put there. The first H.264 video offers to fetch it: about
half a megabyte, once per user, into `%LOCALAPPDATA%\PawOS\Decoders` (started from the disc:
the temp folder). Only the one file whose SHA-256 is in `cisco.cpp` is
ever loaded. Cisco's conditions are met by the menu "Phone videos (H.264)": a switch, Cisco's line, and the full licence
(`cisco-licence.txt`).

**HEVC** (H.265, newer iPhones), AV1 and WMV 9 pictures cannot be shown yet. The player says so, and still plays the sound.

## PDF safety

PDFium is built without JavaScript and without XFA forms. Nothing in a PDF can start a program. A link to the web asks
first, and only `http`, `https` and `mailto` work. Filling in forms isn't there yet, filled-in ones are shown.

## Building

`CMakeLists.txt` builds `programs` as a project of its own, with the compiler's own Windows headers, because the two
engines need them. It needs a 64-bit build with GCC 13 or newer; other builds leave the two programs out, and the old
player keeps its files. With `nasm` installed the player gets FFmpeg's hand-written fast parts, without it videos need
much more of the processor.

To try them on Linux with Wine, see the top of `programs/CMakeLists.txt`.

## The borrowed parts (`programs/3rdparty`)

| Part | Version | Licence |
|---|---|---|
| FFmpeg | 9.1, unchanged files, only those we use | LGPL 2.1 or later |
| PDFium | chromium/8251 with three small changes for GCC and libjpeg 9 (see `take_pdfium.py`), with FreeType, Little CMS, OpenJPEG, AGG, Abseil, ICU, Highway, fast_float, dragonbox | Apache 2.0, BSD and similar, see each folder |
| OpenH264 | 2.7.0, only the header files | BSD |

**A newer FFmpeg:** unpack it, run `3rdparty/configure-ffmpeg.sh` and `make` in one empty folder, the same script with
`--disable-x86asm` in a second one, then `3rdparty/take_ffmpeg.py`.
**A newer PDFium:** see the top of `3rdparty/take_pdfium.py`. PDFs come from strangers, so keep it fresh.
