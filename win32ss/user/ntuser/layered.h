/*
 * PROJECT:          ReactOS Win32k subsystem
 * LICENSE:          GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:          Layered window support
 * COPYRIGHT:        Copyright 2026 Oleg Dubinskiy <oleg.dubinskiy@reactos.org>
 */

#pragma once

BOOL
FASTCALL
IntLayeredGetState(
   _In_ PWND pWnd);

BOOL
FASTCALL
IntLayeredSetState(
   _In_ PWND pWnd,
   _In_ BOOL Set);

BOOL
FASTCALL
IntIsLayeredWindow(
   _In_ PWND pWnd);

VOID
FASTCALL
IntLayeredFreeWindow(
   _In_ PWND pWnd);

VOID
FASTCALL
IntLayeredPreUpdate(
   _In_ PWND pWnd);

VOID
FASTCALL
IntLayeredPostUpdate(
   _In_ PWND pWnd);

VOID
FASTCALL
IntLayeredRefresh(
   _In_ PWND pWnd,
   _In_opt_ const RECTL *prcDirty);

BOOL
FASTCALL
IntUpdateLayeredWindowI(
   _In_ PWND pWnd,
   _Inout_ UPDATELAYEREDWINDOWINFO *info);

/* See-through popups (PawOS) */

extern LONG gcGlassWindows;

VOID
FASTCALL
IntGlassSet(
   _In_ PWND pWnd,
   _In_ BOOL Set);

VOID
FASTCALL
IntGlassFree(
   _In_ PWND pWnd);

VOID
FASTCALL
IntGlassMoving(
   _In_ PWND pWnd,
   _In_ const RECTL *prcNew,
   _In_ BOOL Showing);

BOOL
FASTCALL
IntGlassBitBlt(
   _In_ HDC hdcDest,
   _In_ INT x,
   _In_ INT y,
   _In_ INT cx,
   _In_ INT cy,
   _In_ HDC hdcSrc,
   _In_ INT sx,
   _In_ INT sy);

/* Moving pictures behind the desktop icons (PawOS, live.c) */

extern LONG gcLiveWindows;

VOID FASTCALL IntLiveFree(_In_ PWND pWnd);
BOOL FASTCALL IntLiveSetProp(_In_ PWND pWnd, _In_ ATOM Atom, _In_opt_ HANDLE Data);
VOID FASTCALL IntLiveClip(_In_ PWND pWnd, _Inout_ PREGION prgn);
VOID FASTCALL IntLiveStretchBlt(HDC hdcDest, INT x, INT y, INT cx, INT cy, HDC hdcSrc, INT sx, INT sy,
                                INT scx, INT scy, DWORD dwRop);
VOID FASTCALL IntLiveSetDIBits(HDC hdcDest, INT x, INT y, DWORD cx, DWORD cy, INT sx, INT sy, DWORD StartScan,
                               DWORD ScanLines, LPBYTE Bits, LPBITMAPINFO bmi, DWORD ColorUse,
                               UINT cjMaxBits, UINT cjMaxInfo);
VOID FASTCALL IntLiveStretchDIBits(HDC hdcDest, INT x, INT y, INT cx, INT cy, INT sx, INT sy, INT scx, INT scy,
                                   LPBYTE Bits, LPBITMAPINFO bmi, DWORD ColorUse, DWORD dwRop,
                                   UINT cjMaxInfo, UINT cjMaxBits);
BOOL FASTCALL IntLiveRead(HDC hdcDest, INT x, INT y, INT cx, INT cy, HDC hdcSrc, INT sx, INT sy);
