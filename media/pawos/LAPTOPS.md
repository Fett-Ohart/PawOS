# PawOS on laptops

What laptops need beyond a desktop PC, where it lives, and how it was tested.
Nothing here has run on a real laptop yet (2026-12-31).

| Part | State | Where |
|---|---|---|
| Touchpad on the I2C bus (nearly every laptop since about 2015) | Works in the pretend laptop: moving, tap, double tap, tap and drag, two-finger scroll, two-finger tap for right click, pressing the pad left and right | `drivers/i2c` |
| Older PS/2 touchpad and built-in keyboard | Work as a plain mouse and keyboard | `drivers/input/i8042prt` |
| Battery level, charger | Works in the pretend laptop | `drivers/acpi/cmbatt`, `drivers/battery`, `ntoskrnl/po/power.c` |
| Phone internet over the USB cable | See `drivers/usb/usbrndis` | RNDIS (most Android phones), CDC-ECM, CDC-NCM (newer phones) |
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

## Firmware that names missing parts

Laptop firmware lists (`_DEP`) which device needs which other one. PawOS has no driver for some of those, so a device
waits 6 seconds at most and then starts anyway, and the PCI bus never waits. A `_DEP` entry that makes no sense is
written to the log instead of stopping the PC.
