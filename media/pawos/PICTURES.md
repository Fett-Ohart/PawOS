# WebP, AVIF and iPhone pictures

## WebP: works

Read by the system itself (`windowscodecs.dll`, the Windows Imaging Component) with Google's libwebp, and passed on by
GDI+, so every program that asks the system can open it: the picture viewer, Paint, the peek window, "Make smaller
copies", the desktop background.

- `sdk/lib/3rdparty/libwebp`: the reading half of libwebp, unchanged. Its README.pawos says how to update it, and why
  updates matter.
- `dll/win32/windowscodecs/webpformat.c`: the reader. Moving pictures come out as finished frames in full size.
- `dll/win32/gdiplus/image.c`: WebP and HEIF in the list of formats, with the numbers newer Windows versions use, and the
  times of moving pictures in the same place as for GIF.
- `dll/win32/shimgvw`: turns pictures upright by their EXIF note, for WebP as well as JPEG.

PawOS doesn't write WebP, like Windows. Paint asks for another format when a WebP picture is saved. GDI+ used to empty
the file before it noticed that it couldn't write the format; now it looks first.

Not there: the notes in a WebP picture (camera, date, frame times) for programs that ask WIC for them directly.

## AVIF and iPhone pictures (HEIC): with the extras

PawOS reads both kinds of files, but the decoders for what's inside aren't part of it, because others claim patents on
them. Whoever wants them ticks the box for proprietary extras in Setup or the Control Panel, or clicks the text in the
picture viewer (Josh's decision, 2026-12-31: a box in the installer, "like everyone else does").

| Pictures | Decoder | File in `%ProgramFiles%\PawOS Extras` | Who claims patents |
| --- | --- | --- | --- |
| AVIF (web) | dav1d (AV1), BSD | `dav1d.dll` | Its makers give theirs away. Dolby is suing over AV1; Nokia is said to claim the way the file is built |
| HEIC (iPhone) | libde265 (HEVC), LGPL | `libde265-0.dll` and three helpers | Two patent pools (Access Advance, Via LA) and owners outside both |

- 32-bit programs use the files in the folder `x86` there.
- `pawextra.exe` fetches the ready Windows files of the MSYS2 project from MSYS2's own servers and checks their
  fingerprints. HEVC files never go onto a disc, a stick or our GitHub. That keeps us from handing them out; it is no
  licence, and nobody offers a paid-up one for everybody the way Cisco does for H.264.
- Nothing is registered. The system looks for the files each time it opens such a picture, so there's no restart, and
  deleting the folder switches it off.

How it's built:

- `sdk/lib/3rdparty/libavif`: understands the files, for HEIC as well (our change). Its README.pawos has the details.
- `dll/win32/windowscodecs/heifformat.c`: the reader for all programs that ask WIC. It also crops, turns and mirrors as
  the file says. Without the decoder it answers "component not found", like a Windows without the extension from its
  store, and WIC goes on to a reader that another program may have added.
- `dll/win32/gdiplus/image.c`: passes them on to programs that ask GDI+, with the times of moving AVIF pictures.
- `dll/win32/shimgvw`: the text to click when the decoder is missing.

Not there: HDR pictures look pale, because their brightness isn't adapted to the screen. Notes in the pictures (camera,
date) aren't passed on. Moving HEIC pictures and the film of a Live Photo aren't read, only the still picture. The text in
the viewer is only in English so far. The 32-bit decoders are a little older, MSYS2 stopped making new ones.
