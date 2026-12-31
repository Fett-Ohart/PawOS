# hpcups

HP's own open driver for its inkjets and lasers, out of [HPLIP](https://developers.hp.com/hp-linux-imaging-and-printing) 3.26.4.

- `src/`: hpcups as it comes from HP (BSD license, HP Development Company). Changed, each place marked with "PawOS":
  the messages go nowhere, buffers got a few bytes more (it reads past the end of them), LJColor starts counting at 0.
  Not here: what needs HP's closed plugin (ZjStream, ZxStream, hbpl1), JPEG (QuickConnect, JetReady), and ErnieFilter,
  which Debian found not to be free. The print modes for the DeskJet 815C are Debian's.
- `driver.cc`: takes the place of HPCupsFilter.cpp. Feeds it pages from PWG Raster and settings from `models.h`
- `models.py`: makes `models.h` out of HPLIP's `hpcups.drv.in`, with Debian's margins for the DeskJet 990C.
  A new version of HPLIP only needs this again.
- `COPYING`: HPLIP's licenses

Tested on Linux with one printer of every kind in the list: apart from names and the time in the header, the output is
the same, byte for byte, as that of Debian's hpcups. Color, gray, and both sides. Two color lasers differ, because
hpcups starts counting at a random number there.
