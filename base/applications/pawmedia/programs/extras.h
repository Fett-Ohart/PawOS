/*
 * PROJECT:     PawOS Player
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Optional pieces that aren't part of PawOS itself
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

#ifdef __cplusplus
extern "C"
{
#endif

/* Where a piece is when somebody chose it in Setup: only administrators can write there. path: MAX_PATH letters */
BOOL Extras_Path(LPWSTR path, LPCWSTR file);
BOOL Av1_Load(void);    /* FALSE: this PC doesn't have the AV1 decoder */

#ifdef __cplusplus
}
#endif
