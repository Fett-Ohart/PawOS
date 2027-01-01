# PawOS on laptops

What laptops need beyond a desktop PC, where it lives, and how it was tested.
Nearly all of it has only run in virtual laptops. Real ones so far: the touchpad, see below (2027-01-01).

| Part | State | Where |
|---|---|---|
| Touchpad on the I2C bus (nearly every laptop since about 2015) | Works in the pretend laptop: moving, tap, double tap, tap and drag, two-finger scroll, two-finger tap for right click, pressing the pad left and right | `drivers/i2c` |
| Older PS/2 touchpad and built-in keyboard | Work as a plain mouse and keyboard | `drivers/input/i8042prt` |
| Battery level, charger | Works in the pretend laptop | `drivers/acpi/cmbatt`, `drivers/battery`, `ntoskrnl/po/power.c` |
| Phone internet over the USB cable | See `drivers/usb/usbrndis` | RNDIS (most Android phones), CDC-ECM, CDC-NCM (newer phones) |
| Wi-Fi | The window (`pawwifi`), the sign beside the clock, wrong password, open networks, remembering, joining by itself: work with the graft's pretend radio. The Realtek driver has never met a real chip | `base/applications/network/pawwifi`, radio drivers: `drivers/graft` on its own branch |
| Sleep, closing the lid, power and sleep buttons | Work in the pretend laptop. A light sleep, see below | `ntoskrnl/po/sleep.c`, `win32ss/user/ntuser/power.c`, `base/system/winlogon/power.c` |
| Screen brightness, special keys | Work in the pretend laptop, through the firmware (the standard way and HP's) and on USB keyboards (not tried) | `drivers/bus/acpi_new/drivers/laptop.c`, `win32ss/user/ntuser/brightness.c` |

## Sleep

- It is a light sleep: every program stands still, the screen goes dark and its light goes down, the processors idle.
  The firmware's real sleep (S3) is still to come. So a sleeping laptop uses less, but far from nothing: overnight
  it belongs on the charger.
- Programs hear of it like in Windows (`WM_POWERBROADCAST`), and they ask for it with `SetSuspendState` or
  `NtInitiatePowerAction`. The kernel calls it `SystemS1`. Hibernate isn't there, a wish for it ends in sleep.
- Who decides: Winlogon reads the user's choices from Power Options (what the lid, the power button and the sleep
  button do), and locks the PC first if the account has a password and "ask for a password" is on.
- What wakes: a key, a mouse button, the power button, opening the lid. Moving the mouse doesn't. With the lid shut
  only the power button and opening it do, so that nothing wakes in a bag.
- The first second after falling asleep wakes nobody, because the key that asked for the sleep is still down.

## Brightness and special keys

- `sdk/include/reactos/drivers/pawlaptop.h` has all of it: two doors to the brightness (the graphics card's driver,
  the firmware) and one callback by which drivers report keys. win32k does the work, so the keys also work on the
  sign-in screen. Every window gets the registered message `PawBrightnessChanged` afterwards.
- The taskbar (`base/shell/explorer/brightness.cpp`) then shows a small sign with a bar that can be dragged. The
  battery's right-click menu opens it too, for laptops without such keys.
- A grafted graphics driver offers `\Device\PawBacklight0` by itself when Linux' part registers a backlight. That way
  has only been compiled so far; drivers joined before 2027-01-01 have to be joined again for it.
- Known makers: the standard ACPI way, ASUS, HP. What the firmware reports and nobody knows is in the log
  ("Laptop: ..."). The keys for the touchpad, the radio and the keyboard's own light are recognized and do nothing yet.

## The touchpad drivers

- `pawi2c.sys` drives the I2C controller (Synopsys DesignWare: AMD `AMDI0010`, Intel LPSS on PCI and ACPI).
- `i2chid.sys` speaks HID over I2C and is a HID miniport. If the device is a precision touchpad, `touchpad.c`
  turns fingers into an ordinary mouse, so nothing above it had to change.
- The ACPI driver answers `IOCTL_PAWACPI_I2C_CONNECTION` (`drivers/i2c/pawi2c.h`): which controller, which address,
  and where the HID descriptor starts.
- There is no GPIO driver, so the touchpad's interrupt can't be used. On AMD laptops (`AMDI0030`) the level of its line
  can be read, though, and the touchpad is only asked when it calls. Elsewhere, or if the line turns out to be dead, it
  is asked for news all the time, often while a finger is down and rarely otherwise.
- Why that matters: the first real AMD laptop (Elan 04f3:30ba) had clicks and selection boxes nobody asked for. Linux
  saw the same with this family: read while it has nothing to say, it loses reports and forgets how many fingers are
  down. The old `touchpad.c` took that for a lifted finger, and a finger down again for a tap and a drag. Now a finger
  that isn't mentioned stays for a moment, a finger back at the same place within 25 ms never left, and a drag has to
  start where the tap was. `drivers/i2c/i2chid/tests` has such broken reports. Not yet tried on that laptop.
- The log gets the first 24 reports as they came and now and then a count of the odd ones (`i2chid:`).
- The finger logic has a test that runs on any Linux PC:
  in `drivers/i2c/i2chid/tests`: `gcc -DPAD_TEST -I.. -fsanitize=address,undefined touchtest.c ../touchpad.c && ./a.out`

## Wi-Fi

- A grafted Linux radio driver looks like a plain network card to PawOS, and adds a door for programs, `\\.\PawWifi0`.
  `sdk/include/reactos/pawwifi.h` describes it: state, look around, list, join, leave, forget.
- The driver keeps the known networks and joins them by itself, so it works before anybody has signed in. They are in
  `HKLM\SYSTEM\CurrentControlSet\Control\PawWifi`, which only SYSTEM and Administrators may open. The passwords are
  not encrypted there.
- `pawwifi.exe` is the window. The sign beside the clock opens it when the door is there, else the older `wlanui.exe`.
  Opened by the sign (`/sign`), either one closes at a click anywhere outside, a second click on the sign, or Esc.
  Started in any other way, such as by Setup, it stays like an ordinary window.
- There is one network icon beside the clock. With a radio in the PC it is the Wi-Fi sign (`stobject`): bars on Wi-Fi,
  the cable picture as soon as a cable works, a red X only when nothing is connected; a click opens the Wi-Fi list.
  Without a radio, `netshell` shows the icon of one connection, a working one first. VPNs keep their own icon.
  Details of each card are in Network Connections.
- Missing: WPA3-only networks, company networks with a user name, several radios at once, wlansvc for programs.

## Firmware that names missing parts

Laptop firmware lists (`_DEP`) which device needs which other one. PawOS has no driver for some of those, so a device
waits 6 seconds at most and then starts anyway, and the PCI bus never waits. A `_DEP` entry that makes no sense is
written to the log instead of stopping the PC.
