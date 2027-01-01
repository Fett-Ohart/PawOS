/*
 * PROJECT:     PawOS Task Manager
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Smooth graphs in the colors of the chosen look
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

typedef struct _PAWPLOT
{
    const BYTE *Points;     /* a ring, in percent */
    UINT Count;
    UINT Newest;
    COLORREF Color;
    BOOL Fill;
} PAWPLOT, *PPAWPLOT;

extern PAWUI PawUi;
extern COLORREF PawColorCpu, PawColorMem, PawColorKernel;

void PawGraph_LoadLook(void);
/* Draws into a bitmap of its own first, so nothing flickers. The first plot lies at the back.
 * Name is a few small letters in the corner, or NULL. */
void PawGraph_Draw(HDC hdc, const RECT *Rect, const PAWPLOT *Plots, UINT PlotCount, PCWSTR Name);
void PawGraph_Meter(HDC hdc, const RECT *Rect, INT Percent, INT SecondPercent, COLORREF Color, PCWSTR Text);

/* The two small graphs above the list of programs */
BOOL PawStrip_Create(HWND hParent);
INT PawStrip_Height(void);
void PawStrip_Move(INT x, INT y, INT cx);
void PawStrip_Update(void);
