# PawOS on laptops

What laptops need beyond a desktop PC, where it lives, and how it was tested.
Nothing here has run on a real laptop yet (2026-12-31).

| Part | State | Where |
|---|---|---|
| Touchpad on the I2C bus (nearly every laptop since about 2015) | Works in the pretend laptop: moving, tap, double tap, tap and drag, two-finger scroll, two-finger tap for right click, pressing the pad left and right | `drivers/i2c` |
| Older PS/2 touchpad and built-in keyboard | Work as a plain mouse and keyboard | `drivers/input/i8042prt` |
| Battery level, charger | Works in the pretend laptop | `drivers/acpi/cmbatt`, `drivers/battery`, `ntoskrnl/po/power.c` |
| Phone internet over the USB cable | See `drivers/usb/usbrndis` | RNDIS (most Android phones), CDC-ECM, CDC-NCM (newer phones) |
| Wi-Fi | The window (`pawwifi`), the sign beside the clock, wrong password, open networks, remembering, joining by itself: work with the graft's pretend radio. The Realtek driver has never met a real chip | `base/applications/network/pawwifi`, radio drivers: `drivers/graft` on its own branch |
| Closing the lid | Nothing happens, on purpose: there is no sleep yet | |
| Sleep, screen brightness, function keys | Missing | |

## The touchpad drivers

- `pawi2c.sys` drives the I2C controller (Synopsys DesignWare: AMD `AMDI0010`, Intel LPSS on PCI and ACPI).
- `i2chid.sys` speaks HID over I2C and is a HID miniport. If the device is a precision touchpad, `touchpad.c`
  turns fingers into an ordinary mouse, so nothing above it had to change.
- The ACPI driver answers `IOCTL_PAWACPI_I2C_CONNECTION` (`drivers/i2c/pawi2c.h`): which controller, which address,
  and where the HID descriptor starts.
- There is no GPIO driver, so the touchpad's interrupt can't be used. It is asked for news instead, often while a
  finger is down and seldom when idle.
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
