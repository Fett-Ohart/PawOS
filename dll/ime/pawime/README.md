# Typing Japanese, Chinese and Korean

One file, `pawime.ime`, for four languages. Add one in Control Panel > Regional and Language Options > Languages >
Details... > Add, then switch with the letters beside the clock or with Alt+Shift.

| | Type | Then |
|---|---|---|
| Japanese | sounds in Latin letters: `nihongo` | Space converts, Space again shows the list, Enter is done. Left/Right go to another part, Shift+Left/Right make it shorter or longer. F6-F10: Hiragana, Katakana, half Katakana, wide and plain Latin letters. Alt+\` or the Kanji key switches to plain typing |
| Chinese, Pinyin | `nihao` | the list is always open: Space takes the first one, 1-9 another. A tap on Shift switches to English |
| Chinese, Bopomofo | the usual keys (`su3cl3`) | the text converts by itself, Down opens the list, Enter is done. A tap on Shift switches to English |
| Korean | the usual two-set keys (`gksrmf`) | nothing. Right Ctrl shows the Chinese characters, right Alt or Shift+Space switches to English |

What people pick is offered first the next time. That's kept in `%APPDATA%\PawOS\Ime` and never leaves the PC; the
Properties button of the keyboard (Text Services) forgets it. In password boxes everything is off.

## Parts

- `engine.c`: from sounds to words. Knows nothing about Windows, so it can be tested alone: `test/engine_test.c`.
- `dict/*.dic`: the words, made by `make_dicts.py`. Installed into `C:\ReactOS\ime`, not system32: 32-bit programs must
  find them as well. They are only mapped, so all programs share one copy in memory.
- `letters.c`: Kana from Latin letters, Bopomofo keys, Hangul, punctuation.
- `pawime.c`: the interface to Windows (IMM32): what a key does.
- `ui.c`: the list, and the typed text for programs that don't show it themselves.
- The keyboards: `boot/bootdata/hivesys.inf`, `Keyboard Layouts\E001....` and `E0020411` (Japanese on a US keyboard).

## Where the words come from

| Language | Source | License |
|---|---|---|
| Japanese | Mozc's open dictionary (IPAdic, Okinawa dictionary), the more common 60 percent | BSD 3-Clause and theirs |
| Pinyin | Google Pinyin from Android (libgooglepinyin) | Apache 2.0 |
| Bopomofo | libchewing | LGPL 2.1 or later |
| Hanja | libhangul | BSD 3-Clause |

## Not there yet

Converting text again that was typed before, Hanja for whole words, Wubi and Cangjie, double Pinyin, fuzzy Pinyin.
