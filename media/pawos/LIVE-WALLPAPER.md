# Live wallpapers

Right-click the desktop, Properties, Desktop: the list has five moving scenes, and "Browse..." also takes videos. Off until
somebody picks one. Nothing is downloaded, there is no sound, no account and nothing is noted about anybody.

The same groundwork lets other people's wallpaper programs (Wallpaper Engine, Lively Wallpaper, mpv) draw behind the
desktop icons the way they do on Windows.

Tested in QEMU on 2027-01-01: our scenes, a VP9 video, mpv inside the wallpaper window, a small DirectX 11 program (DXVK,
both old and flip swap chains), two screens, battery, a restarted desktop. Not tested: a real PC, an installed PawOS, Wallpaper
Engine and Lively themselves. VLC's own wallpaper mode doesn't work: it waits for the video overlays of Windows XP's time.

## The parts

| Part | What it does |
|---|---|
| `win32ss/user/ntuser/live.c` | Keeps the icons on top of a picture that changes all the time |
| `dll/win32/shell32/shelldesktop/CLiveDesktop.cpp` | The windows other programs look for, and the icons' side |
| `base/applications/pawmedia/programs/live.cpp`, `scenes.cpp` | `pawlive.exe`: our scenes and videos |
| `dll/cpl/desk/live.c` | Display Properties |

## How it works

Windows since 8 puts the desktop together from finished pictures of every window (DWM). PawOS draws straight to the screen, so
icons over a moving picture need their own way:

1. A program sends Progman the message 0x052C. The desktop then has the windows that such programs know from Windows 10:
   `WorkerW` (with `SHELLDLL_DefView`, the icons) above a second, empty `WorkerW` above `Progman`. The program makes its
   window a child of the second one.
2. The icons' window tells win32k which parts of it have something to show (properties `PawLiveIcons` and `PawLiveBack`,
   only on a program's own windows). Everywhere else the wallpaper's window is visible and draws directly to the screen.
   Clicks don't care: the icons' window gets all of them.
3. win32k writes everything that is drawn into the wallpaper's windows (BitBlt, StretchBlt, SetDIBitsToDevice,
   StretchDIBits; Vulkan, OpenGL and DirectX end up there too) into a picture of its own as well, and tells the shell.
4. The shell puts the icons over that picture, only where there are icons. It knows how see-through every dot of the icons
   is because it draws them once on black and once on white.

A graphics driver that one day shows pictures without going through these four calls needs to hand them to `live.c` too.

## pawlive.exe

Works without any graphics driver. A scene is one of our wallpapers plus movement; only the 64 x 64 tiles that changed are
drawn again. It uses at most about a quarter of one processor core and draws fewer pictures on slow PCs. It rests while
nobody sees it (a game, a maximized window, the screen saver, the lock screen), and on battery unless "Keep moving on battery"
is on. Settings: `HKCU\Software\PawOS\LiveWallpaper`, explained at the top of `live.cpp`.

At the same time a still picture becomes the ordinary wallpaper. So there is always something behind the icons, and as soon as
anything sets another wallpaper, the moving one ends by itself.

Videos: the same formats as PawOS Player. H.264 needs Cisco's decoder, which only the Player fetches, and only after asking.

To look at a scene without a desktop (also in Wine): `pawlive /frames firstsnow 1920 1080 12 snow.bmp`
