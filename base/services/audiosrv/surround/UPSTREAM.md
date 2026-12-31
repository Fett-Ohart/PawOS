# Surround data from SADIE II

`sadie-ii-d1.f32` is a small part of the SADIE II Database, version 2-2, by
the AudioLab, Department of Electronic Engineering, University of York:
Copyright 2018, University of York, Apache License 2.0 (LICENSE-APACHE here).

- Record: https://zenodo.org/records/12092466 (DOI 10.5281/zenodo.12092466)
- File: `D1_HRIR_SOFA.zip`, in it `D1_48K_24bit_256tap_FIR_SOFA.sofa`
- Paper: https://doi.org/10.3390/app8112029

It says what a sound from each direction becomes at the two ears of a dummy
head (a Neumann KU 100). The audio service uses it to play 5.1 and 7.1 game
sound in plain headphones (`../surround.c`).

The file is the one Lantern Audio uses (its `assets/surround`), unchanged.

## Changes against York's data (made for Lantern Audio)

- Only 7 of the 8802 directions: 30, 330, 0, 135, 225, 90 and 270 degrees at
  ear height, for the front left and right, centre, rear and side speakers.
- All turned down by one and the same amount, and saved as 32-bit floats at
  48 kHz: for each speaker 256 samples for the left ear, then 256 for the
  right.
