# How a PawOS window looks

One page for everybody who builds a window. The short version: **sleek, flat, no boxes behind things, and every color
comes from the look that the user picked.** There are nine PawOS looks, dark and light, and people switch between them.

## The rules

1. **One surface.** The window is one color from edge to edge (`Face`). No cards, panels, tiles or frames on top of it.
2. **Parts get a heading, not a box.** A bold name in the heading color, a thin line beside it that fades out, and room
   above it (about 18 pixels). A line may also stand between a side bar and the page.
3. **Rows have nothing behind them.** Only the chosen row and the one under the mouse get a soft fill. No stripes.
4. **Icons stand free.** No circle, square or badge behind an icon or a letter.
5. **One main button** in a window: the filled one (`PAWUI_DO`). The others have an outline (`PAWUI_PLAIN`). The red or
   pink one (`PAWUI_DANGER`) is only for closing, deleting, stopping.
6. **Buttons and text can be told apart from what's behind them.** That's not taste, that's practicality. Text needs a
   contrast of 4.5 to 1 or more. Never say something with color alone: "Almost full" stands beside the red bar.
7. **Slim.** Bars 6 pixels thick, rows 32, buttons 30 high, corners rounded by 6 to 8. No thick title strips: the title
   bar already says the program's name.
8. **Boxes that stay:** what people type into, and long lists that scroll. They use `Page` and a thin line.
9. **Alarms may shout, once.** One line in the danger color and one danger button, on the same flat window.
10. **Plain words.** Short sentences, no error numbers first, no "please contact your administrator".

## Somebody from Windows XP feels at home

PawOS is what Windows XP would be if it had never gotten old. A window may look new and do more, but a person who knew
XP has to find everything at once, without searching or reading.

- **Same places, same names, same order.** Display Properties has the tabs Themes, Desktop, Screen Saver, Appearance,
  Settings, in that order. The menus of a folder are File, Edit, View, Favorites, Tools, Help.
- **One Control Panel**, with XP's names ("Add or Remove Programs", "Sounds and Audio Devices"). Never a second app for
  settings beside it. A new setting goes to the entry where an XP user would look first.
- **New things come on top, not instead.** The Device Manager keeps its tree and menus and gets a header and a details
  pane. The Task Manager keeps its tabs and gets graphs above the list.
- **The old ways in still work:** the names for Start > Run (`taskmgr`, `control desk.cpl`), the shortcuts, right-click
  and Properties.
- Things for experts may be hidden from the Control Panel (`don't load` in `boot/bootdata/hivesft.inf`), but they still
  start by name.

## Colors come from the look, always

Not one `RGB(...)` of your own for a background, a text, a line or a button. A window that is purple in Sunny Hills is a bug.

| Color | From | For |
|---|---|---|
| `Face` | `COLOR_BTNFACE` | the window |
| `Page` | `COLOR_WINDOW` | fields and long lists |
| `Text`, `Dim` | `COLOR_BTNTEXT`, mixed towards `Face` | words, second lines |
| `Heading` | the theme's group name color | names of parts |
| `Accent` | `COLOR_HOTLIGHT` | links, numbers, bars, a switch that is on |
| `Pick`, `PickText` | `COLOR_HIGHLIGHT`, `COLOR_HIGHLIGHTTEXT` | the chosen row |
| `Line` | `COLOR_BTNSHADOW` | thin lines, outlines |
| `Danger`, `DangerText` | the theme's close button | close, delete, alarms |

Read them again on `WM_THEMECHANGED`, `WM_SYSCOLORCHANGE` and `WM_SETTINGCHANGE`, and redraw.

## Two ways to get there

**Ordinary controls** (a dialog in a `.rc` file) already follow the look: buttons, lists, tabs, bars. A `GROUPBOX` draws
as a heading with a line, without a box, so use it freely. The program needs `#include <reactos/manifest_exe.rc>`.
Leave out `WS_BORDER`, `WS_EX_CLIENTEDGE`, `SS_SUNKEN` and `SS_ETCHEDFRAME`.

**A window that draws itself** uses the shared code instead of its own shapes:

- `sdk/include/reactos/pawui.h`: the colors, the letters, headings, rows, buttons, switches and bars
- `sdk/lib/pawui/example.c`: a whole small window to copy from
- In `CMakeLists.txt`: `target_link_libraries(yours pawui)` and `add_importlibs(yours uxtheme gdi32 user32 ...)`

```c
static PAWUI Ui;                                    /* zero at the start */
PawUi_Load(&Ui, hWnd);                              /* WM_CREATE, and when the look changes */
FillRect(hdc, &rcClient, Ui.FaceBrush);             /* one surface */
PawUi_Heading(&Ui, hdc, &rc, L"Protection");        /* instead of a box */
PawUi_Row(&Ui, hdc, &rc, hot ? PAWUI_HOT : 0);      /* nothing, unless hot or chosen */
PawUi_Button(&Ui, hdc, &rc, L"Check now", PAWUI_DO, state);
```

`PawUi_Scale` turns a size into pixels. It grows with Large and Extra large letters, so nothing gets cut off.

## Before you show it to anybody

- Look at it in **Moon Glass** (dark), **Sunny Hills** (light) and **Clockwork Cabin** (brown).
- Switch the look while the window is open.
- Set Large letters (Display Properties, Appearance).
- Squint: does anything look like a box in a box? Take the outer one away.
- Ask: would somebody who last used Windows XP find this without help?
