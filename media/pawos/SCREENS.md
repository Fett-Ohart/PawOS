# Several screens

PawOS shows one desktop over all screens. Before this, only one screen could show anything; the others stayed black.

## For people

- **Win+P** (`displayswitch.exe`): PC screen only, Duplicate, Extend, Second screen only. Arrows and Enter, or a click.
  Scripts can use `/internal`, `/clone`, `/extend` and `/external`, like on Windows.
- **Display Properties, Settings**: drag the monitors to where they stand, choose the primary one, extend the desktop or
  show the same picture, "Identify" shows a number on each. Without a "Yes" within 15 seconds everything goes back.
- A new screen joins the desktop on its own at the next start, to the right of the others. Win+P finds it right away.
- Every screen has its own size and its own copy of the wallpaper. The taskbar and the icons are on the primary one.

## How it works (`win32ss`)

| Part | File |
|---|---|
| Which displays, their places and modes | `gdi/eng/mdevobj.c` (`MDEVOBJ`, global: `gpmdev`) |
| One picture for all of them | `gdi/eng/multidisp.c` |
| Changing the arrangement | `gdi/eng/pdevobj.c`, `PDEVOBJ_bChangeLayout`; `user/ntuser/display.c`, `UserChangeDisplaySettings` |
| Monitors | `user/ntuser/monitor.c`, `UserUpdateMonitors` |

- **One display** is drawn to directly, exactly as before. Nothing below matters then.
- **Several displays**: the global PDEV is a "meta device". Its surface is a 32 bit picture in memory, as big as the
  virtual screen. Drawing marks what changed (`MULTI_vMarkDirty`), and a kernel thread copies that to the displays.
- The global PDEV keeps its address when it changes between the two, because device contexts point to it.
- The surface starts at (0,0), the virtual screen may start at a negative place. `ptlDevOff` in a DC is the difference.
- The desktop window's `rcWindow` is the virtual screen. Its `rcClient` starts at (0,0), the corner of the primary
  display, so that its children's coordinates stay screen coordinates. To clip, use `UserGetChildArea`.
- Two displays at the same place show the same picture. Different sizes get black bars.
- In the registry, beside a display's mode: `Attach.ToDesktop`, `Attach.RelativeX` and `Attach.RelativeY`. Without the
  first one nobody has decided yet, and the display joins if it has a monitor.

**What a graphics driver has to do:** one `\Device\VideoN` for each screen, each with its own settings key, list of modes
and picture memory. Two outputs that a driver mirrors by itself look like one screen to PawOS.
A card with several sockets calls `VideoPortCreateSecondaryDisplay` for each further one; `videoprt` keeps its settings beside the
first one's (`Device0_1` beside `Device0`). `HwGetVideoChildDescriptor` is asked again at every Win+P and says
`VIDEO_ENUM_INVALID_DEVICE` while no monitor is plugged in. The list of sizes is asked again too, because another monitor may
be there. Our grafted Linux drivers do all that in `drivers/graft/video/video_glue.c`.

**When a cable comes or goes,** the driver calls `VideoPortEnumerateChildren` once, at PASSIVE_LEVEL, for any screen of its card.
From there:

1. `videoprt` tells win32k (`VideoEnumChildPdoNotifyCallout`). That may come while somebody waits for the driver, so win32k only
   sets an event and returns (`UserMonitorsChanged`).
2. The raw input thread sends Winlogon `LN_MONITORS_CHANGED`.
3. Winlogon (`monitors.c`) waits until nothing has changed for 0.7 seconds, then calls `ChangeDisplaySettingsEx` with
   `CDS_MONITORS_CHANGED` in the name of the user, whose wallpaper it is.
4. win32k asks every display for its monitor again, and arranges the screens only if that changes something:
   a display without a monitor leaves the desktop, and comes back to its old place with its monitor. If no display in use has
   a monitor left, the first one that has takes over. If there is no monitor at all, everything stays as it is.

While the PC is locked the lock screen moves too, and the user's programs, on the desktop behind it, also get `WM_DISPLAYCHANGE`.

## Not there yet

- Vulkan, OpenGL and DirectX programs over two screens weren't tried.
- Every screen uses the same size of letters.
- A graphics driver that doesn't call `VideoPortEnumerateChildren` still needs Win+P after plugging in.
- All of this ran in QEMU with two of its cards, and with one pretend Intel laptop that has two sockets, not on a real PC yet.
