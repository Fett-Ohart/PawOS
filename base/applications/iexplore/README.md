# Internet Browser

The icon on the desktop. If a real browser is on the PC, it opens that one (Firefox, or whichever browser is registered).
A live stick keeps the files over a restart but not the registry, so it also looks in Firefox's usual folders.
If not, it asks once, fetches Firefox from Mozilla, installs it and opens it.

## Why Firefox isn't on the disc

Mozilla lets anyone hand out Firefox free of charge if it is the newest finished version, unchanged, with nothing added. Changed copies need Mozilla's
written yes ([distribution](https://www.mozilla.org/en-US/about/partnerships/distribution/), [trademarks](https://www.mozilla.org/en-US/foundation/trademarks/)).
A copy on a disc is out of date within weeks. So the icon downloads Mozilla's own installer, and nothing of Mozilla's is in this repository or on the disc.
Firefox shows its own terms the first time. That's for the person at the PC to accept, never for us.

## State (2026-12-31, in QEMU, drawn by the processor)

Firefox 162.0.2, 64-bit, opens its window about 25 seconds after the start there (58 before the reading ahead in `ntoskrnl/mm/section.c`) and
shows example.com, wikipedia.org and kernel.org. The menu, new tabs, typing an address, full screen, a download and closing work. The icon went all
the way from the question to an open Firefox.

- **Videos:** WebM and MP4 with VP8, VP9 or AV1 pictures and Opus sound play, and so do MP3 songs. Firefox brings those decoders itself.
- **MP4 with H.264 and AAC** (most other videos): play with sound. AAC comes from our `msauddecmft.dll` (`base/applications/pawmedia`), which
  Firefox finds through Media Foundation. It wants `mfplat`, `mf`, `dxva2` and `evr` all there, or it uses none of it. For H.264, Firefox fetches
  Cisco's decoder from Cisco by itself, shortly after its first start. That file never goes on a disc or into this repository.
- **Save a page as PDF, open and save files:** Ctrl+P, "Save to PDF". The windows for it are the newer kind (`IFileDialog`).
- **Letters:** Chinese, Japanese and Korean, thin and bold, from the font Noto Sans CJK (`media/fonts/doc/NotoSansCJK`).

Not there or not tried:

- Cisco's own H.264 file: the build PC can't reach Cisco, so the test used OpenH264 2.7.0 built from its source. That version gives up after a jump
  in some videos, on Linux just the same.
- Extensions, the camera, long use, a real PC.
- Firefox's sandbox is weaker than on Windows, because `SetProcessMitigationPolicy` says yes and enforces nothing.
- Chromium: not tried again since `mf.dll` is there. Before that it started its processes, but showed no window.

## What PawOS had to learn for it

| Part | What was wrong or missing |
|---|---|
| kernel32, ntdll, advapi32, setupapi, iphlpapi, ws2_32 | about the newest hundred functions; most in `kernel32_vista/modern.c` |
| ucrtbase | C99 math (from musl), checked by `modules/pawos3d/tests/mathcheck.c`, 64- and 32-bit |
| fsrtl, file locks | two processors locking the same file at once damaged the list and froze the desktop: `tests/lockstress.c` |
| ob, `ObReferenceFileObjectForWrite` | writing to a handle that isn't a file left that handle locked forever |
| win32k, message queue | an empty queue kept saying "a posted message is waiting", so a program spun in place |
| win32k and dwmapi, see-through popups | a popup with glass margins of -1 is now blended with the screen beneath (`IntGlassBitBlt`). A change underneath an open popup shows only after it is shown or moved again |
| gdi32, `D3DKMT*` | handles we made up ourselves were sent to dxgkrnl, thousands of tries at each start |
| wined3d | asks once per program whether OpenGL is there, and shows no message box |
| fonts | "PawOS Icons" (ours, CC0) stands in for the Segoe icon fonts; made by `media/fonts/doc/PawOSIcons/make.py` |
| win32k, uxtheme, title bars | a new window title was painted over programs that draw their own title bar (Firefox's tabs). The client area is now left out |
| win32k, monitor list | two programs asking for the monitors at once freed the list twice (blue screen) |
| dwrite | FreeType's face list is shared by all threads and had no lock |
| mm, `MmNotPresentFaultSectionView` | a mapped file was read 4 KB at a time. Now 64 KB, unless the program asked for random access |
| shell32, comdlg32, newer "Open" and "Save as" windows | the file list in them (`ExplorerBrowser`) was missing, so nothing could be saved. It comes from Wine (`shell32/wine/ebrowser.c`). Picking a folder keeps the file name, and the button then opens the folder |
| shell32, `CShellItem` | things lying on the desktop could not say what they are |
| ntdll, `actctx.c` | a new process mapped DLLs of its own program to look for a manifest. The sandbox of Firefox's video plug-in took that for a loaded DLL and crashed |
| afd, polls | a poll that timed out while another processor answered it was freed twice (blue screen 0x19) |
| videoprt, monitor list | counted and filled without a lock: a monitor found in between left the list without its end (blue screen at the next question) |
