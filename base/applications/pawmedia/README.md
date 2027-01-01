# PawOS Player, Reader and Pawparazzi

`pawplay.exe` plays songs and videos, `pawread.exe` shows PDF files, `pawsnap.exe` (Pawparazzi) takes pictures of the
screen and records it. Double-clicking a song, video or PDF opens the first two
(`boot/bootdata/hivemedia.inf` says which kinds). All draw their own buttons in the theme's colors, with the same code
as the PawOS Kit (`../pawkit/canvas.cpp`). MIDI files and audio CDs still open in the old media player.

| File (in `programs`) | What it does |
|---|---|
| `player.cpp` | The player's window: buttons, full screen, next song in the folder, messages |
| `engine.cpp` | Reading, decoding, keeping sound and picture together. The sound card is the clock |
| `h264.cpp`, `cisco.cpp` | H.264 video through Cisco's library, and fetching that library |
| `av1.c`, `extras.h` | AV1 video through dav1d, when it is on this PC |
| `reader.cpp` | The PDF window: scrolling, zoom, find, copy, links, forms, saving, printing |
| `snap.cpp`, `panel.cpp` | Pawparazzi's window, the countdown, the bar and the red dot while it records |
| `pick.cpp`, `draw_on.cpp` | Choosing a window or a part; drawing on a picture |
| `record.cpp`, `encode.cpp`, `sound.cpp` | Copying the screen, making the video, and the sound of the PC and the microphone |
| `ui.h`, `draw.cpp` | The little pictures on the buttons |
| `make_icons.py` | The program icons, from `media/pawos/icons/art` |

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

**Recording:** MP4 is H.264 made by the same file from Cisco, with AAC sound by FFmpeg. Without Cisco's file Pawparazzi
makes WebM: VP8 by libvpx (on the disc, free of charge from Google for everybody) and Opus sound.

**AAC for other programs:** `msauddecmft.dll` (`programs/aacmft.cpp`) is Media Foundation's AAC decoder, ours, around the same FFmpeg
decoder the player uses. Firefox and other programs find it under the number they know from Windows. There is no H.264 one:
Firefox fetches Cisco's by itself.

**AV1** (many web videos) needs dav1d, the decoder VLC and Firefox use too. Its makers give it away free of charge and
Fedora ships it, but not everybody agrees that AV1 is free: Dolby is suing Snap over it in the USA and Brazil (since March
2026), and a court in Rio de Janeiro has told the TV maker Skyworth to stop using Dolby's patents for it (reported in May
2026). So it is not part of PawOS but an extra that people choose in Setup (Josh, 2026-12-31). The player looks for
`dav1d.dll` in the folder for extras each time it opens an AV1 video (`av1.c`). Without it the sound plays, and a button
opens `pawextra.exe /add video`, if this PawOS has that program.

**The folder for extras** is `%ProgramFiles%\PawOS Extras`. Only administrators can write there. An `openh264.dll` in it
is Cisco's file for everybody on this PC; it has to have the same fingerprint as the one the player fetches by itself.

**HEVC** (H.265, newer iPhones) pictures are not shown. We looked for somebody like Cisco (December 2026) and found
nobody: the fees go to two patent pools (Access Advance, Via LA) and to owners outside of both, and nobody pays them for a
decoder that everyone may use. Graphics chips can decode HEVC themselves; using that needs our graphics drivers first, and
a look at whose fee is paid then. Until then: iPhone, Settings, Camera, Formats, "Most Compatible" records H.264.
WMV 9 pictures cannot be shown yet. The player says so for both, and still plays the sound.

## How Pawparazzi records

It works without a 3D driver: the screen is copied with GDI. One thread copies pictures, one makes the video, one collects
the sound. A picture that looks like the one before is skipped (but one goes out each second), so a quiet screen costs
little. If the PC can't keep up, pictures are left out and the sound goes on. The sound is what the sound service plays
(WASAPI loopback). An MP4 is written in pieces and made whole at the end, so a power cut costs only the last seconds.
Whole-screen recordings show no bar, because it would be in the video: the red dot by the clock stops them.

For tests: `pawsnap.exe /record /file C:\x.webm /for 10 /quiet` records ten seconds and writes the result into
`C:\x.webm.txt`. `/part x,y,cx,cy`, `/mic`, `/smooth`, `/shot` and `/draw FILE` work too.

Not there yet: games that take the whole screen with a 3D driver, a picture of a long page, GIF.

## PDF safety

PDFium is built without JavaScript and without XFA forms. Nothing in a PDF can start a program. A link to the web asks
first, and only `http`, `https` and `mailto` work.

## Forms

Text boxes, ticks, choices and lists can be filled in, saved and printed. The light blue that shows where one can type is
never printed. The first save always asks where to, so that an empty form isn't replaced by accident; after that, Ctrl+S
saves to the same place. A PDF with a password keeps it. What doesn't work: boxes that add up by themselves (that is
JavaScript), "send" buttons, XFA forms, and signing. Saving a form that somebody has signed breaks their signature.

## Building

`CMakeLists.txt` builds `programs` as a project of its own, with the compiler's own Windows headers, because the two
engines need them. It needs a 64-bit build with GCC 13 or newer; other builds leave these programs out, and the old
player keeps its files. Pawparazzi is only built with `nasm` installed. With it the player gets the hand-written fast parts of FFmpeg and dav1d, without it videos need
much more of the processor.

**dav1d.dll** is not built with PawOS and must not go on the disc. MSYS2 has a ready one that works (package
`mingw-w64-x86_64-dav1d-1.6.0-1`, the file `libdav1d-7.dll`, renamed). To make it yourself, configure `programs` as its top says and run
`ninja dav1d`. Its licence (`3rdparty/dav1d/COPYING`) has to go wherever the file goes.

To try them on Linux with Wine, see the top of `programs/CMakeLists.txt`.

## The borrowed parts (`programs/3rdparty`)

| Part | Version | Licence |
|---|---|---|
| FFmpeg | 9.1, unchanged files, only those we use | LGPL 2.1 or later |
| dav1d (AV1, not on the disc) | 1.6.0, unchanged files, only those we use | BSD 2-Clause |
| PDFium | chromium/8251 with three small changes for GCC and libjpeg 9 (see `take_pdfium.py`), with FreeType, Little CMS, OpenJPEG, AGG, Abseil, ICU, Highway, fast_float, dragonbox | Apache 2.0, BSD and similar, see each folder |
| OpenH264 | 2.7.0, only the header files | BSD |
| libvpx (the VP8 encoder only) | 1.17.0, unchanged files, only those we use | BSD 3-Clause, with Google's patent grant |

**A newer dav1d:** unpack it, run `3rdparty/build-dav1d.sh` in an empty folder, then `3rdparty/take_dav1d.py`.
**A newer FFmpeg:** first run `3rdparty/build-dav1d.sh` as above (FFmpeg asks for it). Unpack FFmpeg, run `3rdparty/configure-ffmpeg.sh` and `make` in one empty folder, the same script with
`--disable-x86asm` in a second one, then `3rdparty/take_ffmpeg.py`.
**A newer libvpx:** unpack it, run `3rdparty/build-vpx.sh` in an empty folder, then `3rdparty/take_vpx.py`.
**A newer PDFium:** see the top of `3rdparty/take_pdfium.py`. PDFs come from strangers, so keep it fresh.
