# How the grafts arrive

Josh's picture (December 31, 2026): a part without a driver gets its graft by itself, and nobody notices. Like the "generic VGA driver"
people know from Windows: it works, its name says that the maker's driver would be the real thing, and putting that in is all it takes.

## What happens
1. **Setup copies, it starts nothing.** The drivers, their `.inf` files and the firmware that may be passed on lie in the installed PawOS.
   Setup itself and the live desktop keep the plain picture from the BIOS.
2. **The first start fits them.** PawOS looks at each part, finds the `.inf` that names it, and starts exactly one driver for it. A maker's driver wins
   over ours (our `.inf` files name the cards as "compatible" only and carry an old date). No window, no question.
3. **A freeze costs one restart.** A note lies on the disk while a graft starts (`core/guard_nt.c`). Whoever finds it at the next start
   stays off once, after three in a row for good. `/NOGRAFT` in the start options switches all of them off.
4. **A graft that comes later**, with an update or from a stick, finds its part too. PawOS gives up on a part without a driver and doesn't ask again at every
   start; but when other `.inf` files lie in `%windir%\inf` than at the last look, it looks once more at the next start, silently
   (`LookAgain` in `base/services/umpnpmgr/install.c`, value `PawInfFilesSeen` under the part's Enum key).
   An update only has to put the files in place.
5. **The maker's driver is put in:** it takes over, and the graft steps back. If that one fails, ours comes back with one sentence beside the
   clock (`dll/win32/newdev/stepin.c`). Device Manager, Driver tab, has a button for both directions.

## Names
Device Manager says "Generic", the maker and what the part is: "Generic Realtek Wi-Fi Adapter". The provider is PawOS. That it is Linux's driver stands in the
file's details, the credits and the source, where the licence asks for it.

## Who is on for everybody
Only what has worked on a real chip: `PROVEN` in the driver's CMakeLists.txt, and an `.inf` that names just those chips. The others can be started by hand.

| Part | In the install set | Starts unnoticed | Real chip |
|---|---|---|---|
| Wi-Fi RTL8822CE | ready | yes, through Plug and Play | joined a network, internet works, thrown out after 52 seconds; 5 GHz first is waiting for its proof |
| Cable Intel PRO/100 | in | yes | none |
| Other Wi-Fi and cable | built, left out | yes, as soon as they are PROVEN | none |
| NVIDIA, AMD, Intel graphics | not yet | **not yet**: no `.inf`, started by `tests/pawgrafts.c` after the desktop is up | NVIDIA GTX 1650 and Intel UHD (10th generation) started on one laptop, live, picture alive; no program has drawn with them there yet |

## What is missing for graphics
1. `.inf` files for the desktop drivers (`lxi915v`, `lxamdgpuv`, `lxnouveauv`), with names such as "Generic Intel Graphics Adapter".
2. The guard in `plain/plain_glue.c`; the desktop drivers have it since January 1 (`video/video_glue.c`).
3. A way back: if the driver gives up after it has taken the screen, PawOS must get the BIOS's picture back.
4. Two graphics chips in one laptop: the one with the screen draws, the other only serves programs (`plain/`).
5. Firmware is big (NVIDIA about 30 MB a chip family): which files belong on the disc, and which come with an update.
