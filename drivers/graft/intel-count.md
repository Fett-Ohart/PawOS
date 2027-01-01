# Intel graphics: how far the graft is

Counted on 2026-12-31 with Linux 7.4, unchanged. None of these drivers' files are in this repository, and no firmware.
Linux has two drivers for Intel graphics and both are here, because together they cover nearly every Intel PC in use:

| | `xe` | `i915` |
|---|---|---|
| For | Lunar Lake, Panther Lake and Arc "Battlemage". Older ones, from Tiger Lake on, only when forced | everything before that, up to Meteor Lake and Arrow Lake, and the first Arc cards |
| Files that build | 424 of 424 | 483 of 483 |
| Words the translator lacks | 0 | 0 |
| Finished driver | `lxxe.sys`, 3.9 MB | `lxi915.sys`, 4.3 MB |
| Starts and leaves in a virtual machine without a card | 5 of 5 on one processor, 5 of 5 on four | 5 of 5 on one, 5 of 5 on four |
| Has met a real chip | **no** | **no** |

"Lacks 0 words" means every question gets an answer, not that every answer is good enough.

## The pretend chips

QEMU has no Intel graphics, so we made one: `tests/pretend/pawintel.c`, a Comet Lake (10th generation laptops) with one HDMI screen, or a laptop's
built-in one (`laptop=on,screen=off`, with the table a laptop's BIOS leaves behind). It has registers that remember,
the page table, the frame clock with its interrupts, and a screen that asks "who are you?" gets a real answer. What the driver tells it to show, QEMU shows.
With `work=on` its engines follow the driver's orders and report back; they draw nothing.

The second one, `tests/pretend/pawlunar.c`, is a Lunar Lake (2024) for `xe`: other registers, memory of its own, and two small processors (GuC) that give
out the work. They accept Intel's real firmware but don't run it; the file answers in their place. A built-in screen, and with `screen=on` one on HDMI too.

To build them: put `pawintel.c`, `pawlunar.c` and `pawpanel.h` into QEMU's `hw/misc`, add
`system_ss.add(when: 'CONFIG_PCI', if_true: files('pawintel.c', 'pawlunar.c'))` to the `meson.build` there (made with QEMU 8.2.2), then
`-vga none -device VGA,addr=8,id=vid -device pawintel,addr=2,work=on,id=intel` (or `pawlunar,addr=2,id=intel`). `trace=FILE` writes down every register that was touched.

What the older one showed on December 31, 2026, four processors:

- **`lxi915` shows a picture.** With the option `graft.picture=1` a paw appears on the pretend screen, 1680x1050. Started and stopped five times like that.
  The picture is in the PC's own memory, in pieces, written past the processor's cache (`kernel/families/intel/i915/picture.c`).
- **PawOS's whole desktop runs on it**, with `lxi915v.sys`, the same driver in the frame for NT's screens: 1920x1080 on the built-in screen with four
  processors, 1680x1050 over HDMI with one. Plain picture. 3D: Mesa's Vulkan driver runs, but these pretend chips can't draw (`modules/pawos3d-intel`).
  32-bit programs reach it too (Vulkan, DirectX 9 and 11). When a cable comes or goes, the driver tells NT (`VideoPortEnumerateChildren`), and the desktop follows by itself, also behind the lock screen (`media/pawos/SCREENS.md`).
- **A laptop's built-in screen lights up:** the driver finds the BIOS's table (VBT), powers the panel up in the right order and agrees on a speed with it.
  Four starts and stops, four processors.
- The driver's own start-up checks pass: it fills all four engines' contexts, sends orders through its own page tables and gets the interrupts.
- The memory a BIOS sets aside for the chip is found.
- **Intel's real firmware for the screen's sleep states (DMC) loads**, from linux-firmware 20261224, read from a folder of our choice (`firmware_class.path=D:/fw`).

What the newer one showed the same day:

- **`lxxe` starts completely and shows a picture.** All of Intel's firmware (GuC, HuC, GSC) loads, the engines do their start-up work, and it leaves again,
  five times in a row with the built-in screen and three times with HDMI as well, four processors.
- **PawOS's whole desktop runs on `lxxev.sys`**, 1920x1080, with four, two and one processors. Plain picture only.
- **Two screens show two different pictures**, or the same one, or only one of them is on (Win+P). Each has its own sizes. A laptop's panel also offers
  smaller sizes than its own; the card stretches them.
- **A monitor may come and go while PawOS runs**, with both drivers: plugged into the laptop and out again, and as a PC's only screen. In QEMU's monitor
  `qom-set /machine/peripheral/intel cable off` pulls the pretend HDMI cable, `screendump FILE intel 1` takes a picture of that screen.
  If the desktop is only on a monitor whose cable comes out, win32k moves it to the laptop's own screen, and back when the cable returns.
- A real laptop's panel is lit by its BIOS before any driver starts. For that: while the panel is lit by the driver, `qom-set /machine/peripheral/intel bios save:FILE` keeps the state;
  in a fresh VM, before the driver starts, `qom-set /machine/peripheral/intel bios FILE` lights the panel from stolen memory (coloured bands). i915 finds that picture and keeps it.
- The security processor (GSC) only matters for copy-protected video. It gets its firmware, but the helper it wants from Linux (MEI) isn't built.

**The first real chip, December 31, 2026, 9 PM Chicago:** a laptop with an i5-10300H (8086:9bc4), started by hand from the live stick behind the running picture
(`graft.picture=0`). `lxi915` started completely, its log has no error. Right after that the picture stood still. Likeliest cause, not proven yet: Linux switched on
the compressed copy of the picture (FBC). That copy, and the one inside a laptop's panel (PSR), are only refreshed when Linux draws; NT draws without telling it.
In the pretend laptop the log does say "Enabling FBC". `families/intel/intel.c` now switches these off by itself (`graft_family_options`), and `tests/careful.c`
writes every five seconds that the PC is alive, which tells a still picture from a frozen PC.

**Later that evening (10:12 PM):** with these power savers off the same chip runs beside Nouveau and the picture stays alive. That fits the cause above. The 3D cubes closed
early in the first try, reason unknown because that log is lost. `modules/pawos3d/cubes` is the next try.

**Numbers for Overpaw** (`families/intel/{i915,xe}/numbers.c`, asked with `tests/numbers.c`): `hwmon/freq1_input` (clock in Hz), `hwmon/temp1_input` (the
processor's own sensor, which covers the graphics inside it; Arc cards don't answer) and, i915 only, `gpu_busy_percent` (the busiest engine since the last question).
Tried with pretend values: 1050 and 1400 MHz, 47 degrees, 12 to 15 percent while a cube spins and 0 without. In a virtual PC the temperature stays away.
Not through `sysfs_emit`: without CONFIG_SYSFS Linux turns that into an empty answer.

**Not tried, because the pretend chips can't or don't yet:** DisplayPort and USB-C on the outside, starting without any screen, drawing, sleep.

It is an imitation by the same hands that made the translator, so a real chip will find things it doesn't.

## Building them

    python3 tools/new-linux.py try LINUX --with-xe        (or --with-i915)
    python3 tools/new-linux.py join LINUX /some/where/xe.obj
    cmake ... -DGRAFT_XE=/some/where/xe.obj -DGRAFT_I915=/some/where/i915.obj    then    ninja lxxe lxi915 lxxev lxi915v

The two with a `v` are for NT's screens: a service in the group Video, with `framebuf` as its display driver. The other two are for trying out by hand.
`tools/disc-swap.py` puts a driver and a changed registry on a copy of a PawOS disc.

`GRAFT_WORK` must be another folder for each of the two. `xe` borrows the screen code of `i915` and builds it with other settings, so the same file
is compiled twice, once for each. Run `new-linux.py settings LINUX` first: it also has Linux make two headers that `xe` needs.

What only Intel needs is in `kernel/families/intel/`. `missing.c` there lists what says no, or nods.

## Left out on purpose

- Graphics memory shared freely with a program's own memory (`DRM_GPUSVM`, "userptr"): needs Linux's view of a program's memory. Mesa works without it.
- Saving the chip's state after a crash (`I915_CAPTURE_ERROR`), virtual graphics chips for virtual machines, performance counters.

## What a first picture needs

Read in the drivers' code; what works has only met the pretend chips.

| What | State here |
|---|---|
| The table of the laptop's screen (VBT). On UEFI PCs the BIOS leaves it in memory and points to it in the chip's PCI settings (0xFC) | Works on the pretend laptop |
| The memory the BIOS set aside for graphics | Found on the pretend chip |
| Firmware from linux-firmware: `i915/` and `xe/`, for the screen's sleep states (DMC), the chip's scheduler (GuC) and video (HuC) | Goes to `system32\drivers\firmware`, licence beside it. Without DMC there is still a picture. `xe` can't do without GuC, and on Lunar Lake not without HuC and GSC |
| A frame that shows the picture to NT | `video/video_glue.c`, works |
| Switching the chip off to save power | says no, it stays on |
