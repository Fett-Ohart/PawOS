# SpliX

The open driver for lasers that speak Samsung's own language (SPL2, SPLc): Samsung, Xerox, Dell, Lexmark, Toshiba.
Out of [SpliX](https://gitlab.com/ScumCoder/splix) 2.0.1, GPL version 2.

- `src/`: SpliX as it is, each changed place marked with "PawOS". The part that read PPD files is gone.
- `driver.cc`: takes the place of its `main.cpp`. Feeds it pages from PWG Raster and settings from `models.h`
- `models.py`: makes `models.h` out of the PPD files that SpliX builds
- `../jbig/`: jbigkit, which it packs pages with

Tested on Linux with one printer of each of the 17 kinds, gray, color and both sides: the output is the same, byte for
byte, as that of Debian's `rastertoqpdl`.
