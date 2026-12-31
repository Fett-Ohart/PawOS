# Accessibility in PawOS

Everything that Accessibility Options in the Control Panel can switch on, and where it happens.

| Feature | Shortcut | What it does | Where |
|---|---|---|---|
| StickyKeys | Shift five times | Shift, Ctrl, Alt and the Windows key wait for the next key or click. Press twice to lock | `win32ss/user/ntuser/accessibility.c` |
| FilterKeys | Right Shift for 8 seconds | Ignores short or repeated key presses, slows down repeating | same |
| ToggleKeys | Num Lock for 5 seconds | A sound for Caps Lock, Num Lock and Scroll Lock | same |
| MouseKeys | Left Alt + left Shift + Num Lock | The number pad moves the mouse | same |
| SoundSentry | none | The title bar, the window or the screen flashes when a sound is played | same, `AccessSoundSentry()` |
| High contrast | Left Alt + left Shift + Print Screen | The classic look in strong colors, and the old look back afterwards | `dll/cpl/desk/highcontrast.c` |
| Voice (SAPI 5) | none | Lets programs speak | `dll/win32/sapi`, `dll/win32/pawvoice` |

Read Aloud (`base/applications/readaloud`), the Magnifier and the On-Screen Keyboard are programs of their own. Windows
key + U opens Utility Manager, which starts them.

## The way of a key

Every key of a real keyboard goes through `AccessKeyboardInput()` before win32k handles it:

1. **Shortcuts.** The features ask before they turn on. The question is a small program, `sethc.exe N`.
2. **FilterKeys.** Keys that come too soon or don't last long enough end here.
3. **MouseKeys.** Keys of the number pad become mouse movements and clicks.
4. **StickyKeys.** Keeps Shift and the others down until the next key.

Input that programs make (`SendInput`) doesn't go through it. Everything that needs time, like a key that repeats, is
done by `AccessProcessTimers()` in the raw input thread, about every 10 ms.

Win32k doesn't play sounds or start programs. It sends `LN_ACCESSNOTIFY` to Winlogon, which does
(`base/system/winlogon/access.c`). That's how it also works before anybody is logged on. The question is left out there.

The icons beside the clock are in `dll/shellext/stobject/keys.cpp`.

## Flashing

SoundSentry flashes at most about once every 0.6 seconds, whatever plays. Fast flashing can cause seizures, so please keep it
that way.

## High contrast

Winlogon starts `rundll32 desk.cpl,HighContrast`. Turning it on saves the look that was there under
`HKCU\Control Panel\Accessibility\HighContrast\Before` and takes one of the four High Contrast color schemes. Letters stay
at least as large as they were. Turning it off brings the saved look and wallpaper back. Whoever picks another look in
Display Properties meanwhile keeps that one.

The welcome screen has colors of its own and doesn't change yet.

## The voice

`sapi.dll` comes from Wine, see `dll/win32/sapi/README.md` for our changes. The voices are eSpeak NG, the same ones that Read
Aloud uses. "PawOS Voice" speaks the language of the desktop. There is one more voice for each of 29 languages. A quick test
(as a file with the ending `.vbs`):

    CreateObject("SAPI.SpVoice").Speak "Hello from PawOS"

Programs can also save the speech as a WAV file (`SAPI.SpFileStream`). 32-bit and 64-bit programs share the voices.

Missing: listening (speech recognition), and telling a program which word is being spoken.

SerialKeys (special input devices at a serial port) is not supported, and its switch stays grey.
