/*
 * PROJECT:     Test this PC
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Keeps names, addresses and serial numbers out of the file
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

/* A name that must never show up: the user's, the PC's. Up to four of them. */
void HideName(const char *Name);

/* Changes one line of text in place. Size is the room it has, the line can get longer. */
void HideLine(char *Line, size_t Size);
