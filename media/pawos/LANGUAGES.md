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
