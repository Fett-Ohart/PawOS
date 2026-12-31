# PawOS on a TV over HDMI (Radeon RX 6800 and its family)

What a TV needs, what comes along with AMD's Linux driver (the graft, `drivers/graft`), and what we still
have to make. Written 2026-12-31 from Linux 7.4's source and the pages linked below. Nothing here has run
on a real card or TV yet.

## The good news about HDMI 2.1

For years Linux could not do 4K at 120 pictures a second over HDMI on AMD cards, because the HDMI Forum said no.
That is over. The fast connection (FRL) came with Linux 7.2, switched off, and Linux 7.4 switches it on, with
variable refresh rate and the TV's game mode (ALLM). [1] [2] [3]
The RX 6800's own screen part (DCN 3.0) is covered: `dc/resource/dcn30/dcn30_resource.c` in 7.4 sets up one
FRL encoder (`num_hpo_frl = 1`), so **one** HDMI 2.1 TV at a time gets the fast connection. [4]
The graft is built on 7.4 already. FRL is a switch in `amdgpu.dcfeaturemask`, bit 0x400, on by default. [5]

## The list

| What the TV needs | In AMD's driver | Missing in PawOS |
|---|---|---|
| Read what the TV can do (EDID) | yes, over the cable's data wires | hand the EDID on to NT (videoprt keeps it in the registry) so Settings can list the modes |
| 4K at 60 | yes | the screen glue between the driver and NT |
| 4K at 120 | yes, since 7.4 (FRL) | the same glue; 4K at 120 has to appear in Settings |
| No cut-off edges (overscan) | yes: `underscan` with its own borders | tell the TV "this is a PC" (AVI infoframe, IT content), and a slider in Settings for TVs that ignore it |
| Colors: full or limited black | yes, `Broadcast RGB` | a choice in Settings; automatic is right for most TVs |
| Game mode by itself (ALLM), adaptive sync | yes, since 7.4 | a way to ask for them from a full-screen game |
| Sound over the cable, stereo and surround | half: the card sends it, and tells which formats the TV takes (ELD) | our HD Audio driver has to find the card's own sound part, read the ELD, and offer 2, 6 and 8 channels |
| TV goes to sleep or changes input, then comes back | yes: it notices the plug and trains the connection again | NT must keep the desktop as it was while no screen is there, and not fall back to 1024x768 |
| HDR | yes | nothing in PawOS knows HDR yet; later |
| Turning the TV on and off with the PC (CEC) | the driver has the hooks for it; whether an RX 6800's HDMI port has the wire is not checked | later, if at all |
| Readable from the couch | - | done here: the size of everything, `win32ss/user/ntuser/scale.c`. A screen 87 cm or wider counts as a TV; it reads the EDID that videoprt keeps in `HARDWARE\DEVICEMAP\VIDEO`, value `ScreenEdid`, or what the PC's firmware told the boot loader |

## Order of work

1. The screen glue (thread "Graft a Linux driver into PawOS"): 4K at 60, with the EDID handed on.
2. HDMI sound (thread "Add real sound and virtual surround"): stereo first, then 5.1 and 7.1 as plain PCM.
3. Sleep and wake of the TV without losing the desktop.
4. 4K at 120, adaptive sync, game mode.
5. The overscan slider.

## What to try first on the real card

A good cable matters: 4K at 120 needs one sold as "Ultra High Speed". If the picture drops out, turn FRL off with the
driver's `Options` value (`dcfeaturemask` without 0x400). It then runs like HDMI 2.0, 4K at 60.

[1] https://www.phoronix.com/news/Linux-7.2-DRM
[2] https://phoronix.com/news/Linux-7.4-AMDGPU-HDMI-2.1-Go
[3] https://www.phoronix.com/news/AMDGPU-HDMI-2.1-FRL-Default
[4] https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git/tree/drivers/gpu/drm/amd/display/dc/resource/dcn30/dcn30_resource.c?h=v7.4
[5] https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git/tree/drivers/gpu/drm/amd/include/amd_shared.h?h=v7.4
