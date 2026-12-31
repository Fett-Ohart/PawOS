# Languages in PawOS

What works, and where its code is.

- **Reading**: every script that people use daily has letters, and emoji are in color. `media/pawos/fonts/world/README.md`
- **Typing** Japanese, Chinese and Korean: `dll/ime/pawime/README.md`. All other keyboards are plain layouts.
- **Emoji panel** (Win+. or Win+;): `base/applications/pawemoji`. The list is `emoji.txt`, made by `make_list.py` from
  Emojibase (MIT) and Unicode's names. The panel never becomes the active window, so programs keep their caret. It
  remembers the last 40 and the skin color in `HKCU\Software\PawOS\Emoji`, on this PC only.
- **The language of menus and dialogs**, for each person: Regional and Language Options > Languages. It counts from the
  next logon on.

## How the language of menus works

All translations are inside each program (resources), so nothing has to be downloaded. The page writes
`MUILanguagePending` (`NtSetDefaultUILanguage`), winlogon turns it into `MultiUILanguageId` at the next logon, and ntdll
(`find_entry` in `dll/ntdll/rtl/libsupp.c`) looks for a resource in this order: the language that a program chose for its
thread, the language of menus, the same language from another country, the user's formats, the system's language, English.

Before, menus followed the *formats* (dates and money). Now these two are apart, as in Windows: English menus with
German dates work.

**Stays in the language of the installation:** names that Setup wrote once, such as "Accessories" in the Start menu.
**English only:** windows whose texts are in a `lang/paw.rc`, until somebody translates them.

## How a letter finds its font

- win32k (`win32ss/gdi/ntgdi/freetype.c`, "FontLink") draws a text and takes each letter that the font doesn't have from
  the linked fonts (`FontLink\SystemLink` in the registry, else `s_szzDefFontLink`). Color emoji come from there too, also
  those made of several characters: flags, families, skin colors.
- Scripts whose letters change shape (Hindi, Arabic, Thai) go through `usp10`. `ScriptStringAnalyse` picks another font
  for what's missing and hands emoji, Chinese, Japanese and Korean to win32k. `lpk` brings plain `TextOut`, `DrawText`
  and `GetTextExtentPoint32` there, so labels are measured as they are drawn.
- `dwrite` has its own table for browsers and the like. GDI+ draws emoji in one color.
- The two Edit controls (`user32` and `comctl32_v6`) are copies of each other: change both. An emoji of several parts is
  one step for the caret and for Backspace; a click ends the word that is being typed.
