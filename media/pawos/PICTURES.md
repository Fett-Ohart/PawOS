# WebP and iPhone pictures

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

## iPhone pictures (HEIC): waiting for a decision

HEIC pictures are packed with HEVC, and HEVC is patented. The formats PawOS has on board are free to give away, this one
isn't:

- There are two patent pools (Access Advance, and the one Via LA started) and owners outside both. Nobody offers a paid-up reader for
  everybody, the way Cisco does for H.264.
- Access Advance said in 2016 that it wants no money for programs that people download onto a PC after buying it and that
  do all the work on the ordinary processor. That's one pool of two, it doesn't cover a reader that is part of the system,
  and it has conditions.

So PawOS ships no HEVC. What's there instead:

- HEIC files have a name and an icon, and the picture viewer says what to do on the iPhone.
- If a program adds a HEIC reader to WIC, GDI+ and with it the viewer, Paint and the rest use it by themselves.
