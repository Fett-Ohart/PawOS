# Sound in PawOS

From the bottom up:

| Part | Where | What it does |
|---|---|---|
| Bus driver | `drivers/wdm/audio/hdaudbus` | Talks to the sound controller of the PC (Intel HD Audio, also in AMD PCs) |
| Chip driver | `drivers/wdm/audio/drivers/hdaudio` | Works with any sound chip that describes itself the standard way |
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
