/*
 * PROJECT:     PawOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Full color boot animation for 32-bit framebuffers
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

#define FX_PRINTS   16
#define FX_PLACE_STAGGER(Fx) ((LONG)(((ULONGLONG)18 * (Fx)->Scale) >> 16))

struct _FX_CONTEXT;

/* Says whether there is time left to draw more of the sky in this frame */
typedef BOOLEAN (*FX_KEEP_GOING)(VOID);

ULONG FxDataSize(VOID);
struct _FX_CONTEXT* FxCreate(PVOID FrameBuffer, ULONG Width, ULONG Height, ULONG Pitch, const UCHAR* Data, BOOLEAN Hat);
VOID FxDestroy(struct _FX_CONTEXT* Fx);
BOOLEAN FxFrame(struct _FX_CONTEXT* Fx, ULONG Time, ULONG Lit, ULONG End, FX_KEEP_GOING KeepGoing);
BOOLEAN FxReady(struct _FX_CONTEXT* Fx, ULONG Time);
