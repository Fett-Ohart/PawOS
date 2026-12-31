/*
 * PROJECT:     PawOS Audio Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Plays eight channels (7.1) on two, as real surround sound in headphones
 * COPYRIGHT:   Copyright 2026 PawOS contributors
 */

#pragma once

#define SURROUND_CHANNELS   8   /* FL FR C LFE, back left and right, side left and right */
#define SURROUND_MAX_FRAMES 480

BOOL SurroundInit(VOID);

/* Whether there was anything to hear lately. Then SurroundMix must be called, also without new sound. */
BOOL SurroundBusy(VOID);

/* Adds Frames frames of eight channels to Output, which is stereo.
   Without Headphones it's a plain mixdown for speakers. */
VOID SurroundMix(const float *Input, float *Output, ULONG Frames, BOOL Headphones);

/* What one channel is worth in the plain mixdown */
extern const float SurroundPlain[SURROUND_CHANNELS][2];

/* Whether speakers inside the PC are what plays now, as far as the sound card tells */
BOOL BuiltInSpeakersPlay(BOOL Usb);
