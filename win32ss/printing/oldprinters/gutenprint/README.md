# Gutenprint

The big collection: inkjets from Epson and Canon, photo printers, and thousands of lasers that speak PCL.
Out of [Gutenprint](https://gimp-print.sourceforge.io) 5.3.4, GPL version 2 or later. People: `AUTHORS`.

- `main/`, `include/`, `xml/`: Gutenprint as it is, each changed place marked with "PawOS"
- `bundle.*`: packs its data files into one, `gutenprint.dat`, which is how the program reads them
- `driver.c`: finds the printer and feeds it pages from PWG Raster
