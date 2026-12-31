# Sound in PawOS

From the bottom up:

| Part | Where | What it does |
|---|---|---|
| Bus driver | `drivers/wdm/audio/hdaudbus` | Talks to the sound controller of the PC (Intel HD Audio, also in AMD PCs) |
| Chip driver | `drivers/wdm/audio/drivers/hdaudio` | Works with any sound chip that describes itself the standard way |
| USB sound | `drivers/wdm/audio/drivers/usbaudio` | USB headsets, sound boxes and webcam microphones (USB Audio Class 1) |
| Engine | `base/services/audiosrv/engine.c` | Mixes all programs, records, keeps a volume for each program |
| Surround | `base/services/audiosrv/surround.c` | Turns 5.1 and 7.1 into surround sound for headphones |
| For programs | `dll/win32/mmdevapi`, `dll/win32/wdmaud.drv` | WASAPI and the old waveOut/waveIn, both through the engine |

## The chip driver

- **Speakers, headphones, line out.** Each gets a converter of its own when the chip has enough, and all play the same.
  Plug in headphones and the speakers go quiet, pull them out and they come back. The driver listens to the chip's
  message and also looks every 1.5 seconds, because on some PCs the messages get lost.
- **Microphones.** It takes the built-in one, or a plugged-in one as soon as there is one.
- **Realtek.** Most laptops have one of their chips. Some need a few settings before the headset socket works. Those are in
  `PrepareRealtek` and `StartRealtek`, from what Linux knows about them.
- **Volume** starts 14 dB below the loudest.
- **Not there:** digital outputs, HDMI (needs the graphics driver first), more than two channels to real speakers,
  most exceptions for single laptop models. A headset microphone that the maker left out of the chip's list can be added in
  `MissingPins` (`codec.cpp`); the ASUS TUF FX505DT is in there. Linux has thousands of those, and we'd get them with its driver through the graft
  (`drivers/graft`).

## USB headsets, and devices that come and go

Plug in a USB headset and everything that plays moves there after about half a second. Pull it out and it goes back.

- The driver takes everything that calls itself USB Audio Class 1, at 44.1 or 48 kHz. Class 2 devices often have a class 1
  side as well; one that only speaks class 2 is not supported.
- Pulled out: `portcls` takes the device's interfaces back at once, even while a program still has it open. `sysaudio` keeps
  the empty place in its list, because the numbers of the others must not move, and gives it back to the same device when
  it returns. It counts every change, so `wdmaud.sys` knows when to make its list again. Mixers that are already open keep
  the old list until they're closed.
- The engine hears about it in `AudioDevicesChanged` (`pnp.c`), waits 0.4 seconds for the rest of the device, closes what it has
  open, and asks winmm to look again with the message `AE_WINMM_LOOK_AGAIN`. Then `PickDevice` takes the last
  device whose name starts with "USB", or else the PC's own chip.
- Don't try to refresh the list by unloading winmm. It and its drivers hold on to each other, so it never really goes, and
  an empty list stays empty.
- Try it in QEMU: `-device qemu-xhci,id=x -audiodev wav,id=a,path=out.wav`, then in the monitor
  `device_add usb-audio,audiodev=a,bus=x.0,id=hs` and `device_del hs`. Wait until the desktop takes typing first.
- A headset remembers what the last PC told it, such as muted at full volume. So the driver sets -20 dB first and only
  then unmutes. Volumes aren't remembered: plugged in again, it starts at -20 dB again.
- Many headsets call themselves "speaker". One with a microphone counts as headphones, so surround works in it.
- A pretend copy of a real headset: put `drivers/wdm/audio/drivers/usbaudio/test/dev-headset.c` into QEMU 8.2's `hw/usb`,
  add it in `meson.build`, build. `python3 headsets.py` there writes the descriptions of three Razer Barracuda X dongles. Then
  `-device usb-headset,desc=barracudax.bin,dump=/tmp/hs,loud=on,report=barracudax-hid.bin`. What it would play ends up in
  `/tmp/hs-ep<number>.raw`, what the driver told it in `/tmp/hs-log.txt`. Its microphone hears 1000 Hz plus 100 times its
  endpoint number.
- On the live disc the headset is ready some seconds after the desktop, because drivers are installed one after the other.
- **Tried in QEMU:** those three, playing and recording, surround, volume keys, out and in again while playing.
  **Not tried:** any real headset.

Bluetooth headsets: the Bluetooth service (`base/services/bthserv`) takes the whole sound over with `AeTakeOver` and plays it through the air. For the microphone it
offers a ring with `AeBringMicrophone`: 48 kHz, float, both sides the same. The engine then records from there instead of a card. `Wanted` in the ring says whether a program is listening:
only then does the service start a call with the headset, because the music stops for that. Every program that records gets the headset's microphone; the switch is in the
Bluetooth window.

## Surround sound in headphones

Off until somebody switches it on: click the speaker beside the clock, "Surround sound in headphones" (or press S there).
The engine keeps it in `HKLM\SOFTWARE\PawOS\Sound`, value `HeadphoneSurround`.

- On: games are told the PC has 7.1 speakers and send eight channels. Each is played the way it would arrive at both ears
  from its direction. A game has to be started again to notice the switch. One that already sends more than two channels
  changes at once.
- Music and everything else in stereo is left as it is.
- While the speakers inside a laptop play, it's an ordinary mix down to stereo, because this only works in headphones. When
  the sound card can't tell what's plugged in, the engine takes it for headphones.
- The measurements come from the University of York (`base/services/audiosrv/surround/UPSTREAM.md`), picked and prepared
  for Lantern Audio.
- DirectSound games still get stereo, and there is no XAudio2 yet.

## Testing without a real laptop

`drivers/wdm/audio/drivers/hdaudio/test` has a sound chip for QEMU that is made from the listing of a real one:

1. On a Linux PC: `cat /proc/asound/card*/codec#* > chip.txt`. If the chip with the speakers is not the first in it, delete those before it.
2. `python3 -I dump2table.py chip.txt > chip.tab`
3. Copy `hda-laptop.c` into QEMU 8.2's `hw/audio`, add it beside `hda-codec.c` in `meson.build`, build.
4. `-device ich9-intel-hda -device hda-laptop,id=chip,table=chip.tab,dump=/tmp/pin`

What each output would play ends up in `/tmp/pin-<pin>.raw` (16 bit stereo), what the driver told the chip in
`/tmp/pin-verbs.txt`. Microphones hear a tone of 100 Hz times their pin number. In QEMU's monitor,
`qom-set /machine/peripheral/chip plugged <mask>` plugs things in, one bit for each pin.

`around.c` plays a tone on one of eight channels, and `around switch 1` turns surround on.

## When there's no sound device at all

Four things have to happen after the chip driver has started, and each went wrong once:

1. The card's setup leaves commands in `RunOnce` that make the helpers `sysaudio` and `wdmaud`. The device installer
   (`base/services/umpnpmgr/install.c`) runs them right away. If they are still in there, the helpers are missing.
2. `wdmaud.sys` looks for cards again whenever `sysaudio` has a new one.
3. Programs list the devices with `SetupDiGetClassDevs`. A chip that was refused leaves an incomplete entry there, and that
   must not hide the others.
4. A program that was already running looks again by itself (`MMDRV_LookAgain` in `dll/win32/winmm`), as long as it has no
   device. The engine depends on that, too: the volume panel may wake it before the card is ready.
