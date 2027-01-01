# foo2zjs

Rick Richardson's open driver for small lasers that leave all the work to the PC: HP (LaserJet 1000 to P1505, Pro P1102,
Color LaserJet 1500, 2600n), Konica Minolta magicolor, Samsung CLP, Oki, Xerox, Dell and others. GPL version 2 or later.

- `src/`: the ten programs as they are. Only `cups_pages()` in foo2hp.c is gone, because its header isn't free.
- `zjs.c`, `hp.c` ...: one small wrapper for each, so that all ten fit into one program. `program.h` gives their global
  names a prefix and puts our own input and output in the place of stdin, stdout and exit.
- `driver.c`: finds the printer, turns PWG Raster into what the ten want, and calls them with the right switches
- `models.py`: makes `models.h`. It runs foo2zjs' own scripts with stand-ins and writes down the switches they give.
- `../jbig/`: jbigkit, which it packs pages with

Left out, because they want their pages lying on the side: Kyocera KM-1635 and KM-2035, Oki C810.

## Printers that forget everything when switched off

The HP LaserJet 1000, 1005, 1018, 1020, P1005 to P1008 and P1505 need a file from HP after every power-on. It isn't ours
to give away. With `sihp1020.dl` (the number of the printer, `sihpP1005.dl` and so on) in
`%SystemRoot%\system32\spool\firmware`, ippmon sends it by itself; without it, the queue window says what is missing.
Another folder: `FirmwareFolder` in `HKLM\SYSTEM\CurrentControlSet\Control\Print`.

Tested on Linux with one printer of each of the 27 kinds, gray, color and both sides: the same output, byte for byte, as
that of the ten original programs with the same switches (the Color LaserJet 1500 writes the time into it).
