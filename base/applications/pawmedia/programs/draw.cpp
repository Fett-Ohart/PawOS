/*
 * PROJECT:     PawOS Player and Reader
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The kit's way of drawing, compiled with this toolchain's own headers
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include <windows.h>
#include <math.h>

#ifndef min
#define min(a, b) ((a) < (b) ? (a) : (b))
#define max(a, b) ((a) > (b) ? (a) : (b))
#endif

#include "../../pawkit/canvas.cpp"
