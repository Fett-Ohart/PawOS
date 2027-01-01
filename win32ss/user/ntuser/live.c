/*
 * PROJECT:     PawOS Win32k subsystem
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Moving pictures behind the desktop icons
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Wallpaper programs put a window of theirs into the shell's second WorkerW window, which lies behind the
 * one with the icons, and count on a compositing desktop to blend the two. We have no compositor. Instead:
 *
 * - The window with the icons says where it has something to show ("PawLiveIcons", a region). Everywhere else
 *   the picture behind it is drawn straight onto the screen, at no extra cost. The mouse still finds the icons'
 *   window everywhere, so clicking the empty desktop works like always.
 * - Whatever is copied into a window behind the icons is copied a second time into a bitmap that belongs to the
 *   back window ("PawLiveBack"), without the icons' region cut out. Reading from the back window's DC gives that
 *   bitmap, and the shell blends the icons with it. WM_PAWLIVE_FRAME tells it that there is a new picture; the
 *   next one is sent only after the bitmap was read.
 *
 * The shell's half is dll/win32/shell32/shelldesktop/CLiveDesktop.cpp.
 */

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserWinpos);

typedef struct _LIVE_PROP
{
    PREGION prgnIcons;      /* the icons' window: where it shows something, from the window's corner */
    HDC hdc;                /* the back window: everything that was copied behind the icons */
    HBITMAP hbm, hbmOld;
    SIZE Size;
    BOOL Told;
} LIVE_PROP, *PLIVE_PROP;

LONG gcLiveWindows = 0;     /* back windows that exist right now */

static
PLIVE_PROP
LiveGetProp(
    _In_ PWND pWnd,
    _In_ BOOL Create)
{
    PLIVE_PROP Live = UserGetProp(pWnd, AtomLive, TRUE);

    if (!Live && Create)
    {
        Live = ExAllocatePoolZero(PagedPool, sizeof(*Live), USERTAG_REDIRECT);
        if (Live && !UserSetProp(pWnd, AtomLive, Live, TRUE))
        {
            ExFreePoolWithTag(Live, USERTAG_REDIRECT);
            Live = NULL;
        }
        if (Live)
            pWnd->state2 |= WNDS2_PAWDESKTOP;
    }
    return Live;
}

static
VOID
LiveFreeBitmap(
    _Inout_ PLIVE_PROP Live)
{
    if (!Live->hdc)
        return;

    NtGdiSelectBitmap(Live->hdc, Live->hbmOld);
    GreSetDCOwner(Live->hdc, GDI_OBJ_HMGR_POWNED);
    IntGdiDeleteDC(Live->hdc, FALSE);
    GreDeleteObject(Live->hbm);
    Live->hdc = NULL;
    Live->hbm = Live->hbmOld = NULL;
    InterlockedDecrement(&gcLiveWindows);
}

VOID
FASTCALL
IntLiveFree(
    _In_ PWND pWnd)
{
    PLIVE_PROP Live;

    if (!(pWnd->state2 & WNDS2_PAWDESKTOP))
        return;

    pWnd->state2 &= ~WNDS2_PAWDESKTOP;
    Live = UserGetProp(pWnd, AtomLive, TRUE);
    if (!Live)
        return;
    UserRemoveProp(pWnd, AtomLive, TRUE);
    LiveFreeBitmap(Live);
    if (Live->prgnIcons)
        REGION_Delete(Live->prgnIcons);
    ExFreePoolWithTag(Live, USERTAG_REDIRECT);
}

/* The bitmap is as big as the window. It starts with the wallpaper, for screens where nothing moves */
static
BOOL
LiveMakeBitmap(
    _In_ PWND pWnd,
    _Inout_ PLIVE_PROP Live)
{
    INT cx = pWnd->rcWindow.right - pWnd->rcWindow.left;
    INT cy = pWnd->rcWindow.bottom - pWnd->rcWindow.top;
    HDC hdcScreen;

    if (Live->hdc && Live->Size.cx == cx && Live->Size.cy == cy)
        return TRUE;
    LiveFreeBitmap(Live);
    if (cx <= 0 || cy <= 0)
        return FALSE;

    hdcScreen = UserGetDCEx(pWnd, NULL, DCX_CACHE | DCX_WINDOW);
    if (!hdcScreen)
        return FALSE;
    Live->hdc = NtGdiCreateCompatibleDC(hdcScreen);
    Live->hbm = NtGdiCreateCompatibleBitmap(hdcScreen, cx, cy);
    UserReleaseDC(pWnd, hdcScreen, FALSE);

    if (!Live->hdc || !Live->hbm)
    {
        if (Live->hdc)
            IntGdiDeleteDC(Live->hdc, FALSE);
        if (Live->hbm)
            GreDeleteObject(Live->hbm);
        Live->hdc = NULL;
        Live->hbm = NULL;
        return FALSE;
    }

    /* Every program that draws behind the icons uses them */
    GreSetDCOwner(Live->hdc, GDI_OBJ_HMGR_PUBLIC);
    GreSetObjectOwner(Live->hbm, GDI_OBJ_HMGR_PUBLIC);
    Live->hbmOld = NtGdiSelectBitmap(Live->hdc, Live->hbm);
    Live->Size.cx = cx;
    Live->Size.cy = cy;
    InterlockedIncrement(&gcLiveWindows);
    return TRUE;
}

/**
 * @brief
 * SetProp of "PawLiveIcons" (a region or NULL) or "PawLiveBack" (TRUE: start, or start over with the wallpaper;
 * NULL: stop). Only for a top-level window of the calling program.
 **/
BOOL
FASTCALL
IntLiveSetProp(
    _In_ PWND pWnd,
    _In_ ATOM Atom,
    _In_opt_ HANDLE Data)
{
    PLIVE_PROP Live;
    PREGION prgn, prgnNew = NULL;

    if (pWnd->head.pti->ppi != PsGetCurrentProcessWin32Process() ||
        !pWnd->spwndParent || pWnd->spwndParent != UserGetDesktopWindow())
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }

    Live = LiveGetProp(pWnd, TRUE);
    if (!Live)
        return FALSE;

    if (Atom == AtomLiveBack)
    {
        Live->Told = FALSE;
        if (!Data)
        {
            LiveFreeBitmap(Live);
            return TRUE;
        }
        if (!LiveMakeBitmap(pWnd, Live))
            return FALSE;
        IntPaintDesktop(Live->hdc);
        return TRUE;
    }

    if (Data)
    {
        prgnNew = IntSysCreateRectpRgn(0, 0, 0, 0);
        prgn = prgnNew ? REGION_LockRgn(Data) : NULL;
        if (!prgn)
        {
            if (prgnNew)
                REGION_Delete(prgnNew);
            return FALSE;
        }
        IntGdiCombineRgn(prgnNew, prgn, NULL, RGN_COPY);
        REGION_UnlockRgn(prgn);
    }

    prgn = Live->prgnIcons;
    Live->prgnIcons = prgnNew;
    if (prgn)
        REGION_Delete(prgn);
    DceResetActiveDCEs(pWnd);
    return TRUE;
}

/**
 * @brief
 * Cuts a region in screen coordinates down to what the icons' window has to show.
 **/
VOID
FASTCALL
IntLiveClip(
    _In_ PWND pWnd,
    _Inout_ PREGION prgn)
{
    PLIVE_PROP Live = UserGetProp(pWnd, AtomLive, TRUE);

    if (!Live || !Live->prgnIcons)
        return;

    REGION_bOffsetRgn(prgn, -pWnd->rcWindow.left, -pWnd->rcWindow.top);
    IntGdiCombineRgn(prgn, prgn, Live->prgnIcons, RGN_AND);
    REGION_bOffsetRgn(prgn, pWnd->rcWindow.left, pWnd->rcWindow.top);
}

/* Most copies go from bitmap to bitmap, those must not wait for the user lock */
static
BOOL
LiveIsWindowDC(
    _In_ HDC hdc,
    _Out_opt_ PINT pStretchMode)
{
    PDC pdc = DC_LockDc(hdc);
    BOOL Ret;

    if (!pdc)
        return FALSE;
    Ret = pdc->dctype == DCTYPE_DIRECT;
    if (pStretchMode)
        *pStretchMode = pdc->pdcattr->jStretchBltMode;
    DC_UnlockDc(pdc);
    return Ret;
}

/**
 * @brief
 * Is this DC one of a window behind the icons? Then the user lock is held on return, prc has moved to where
 * the picture goes in the returned DC, and LiveDone must follow. Otherwise NULL, and nothing is held.
 **/
static
HDC
LiveFind(
    _In_ HDC hdcDest,
    _Inout_ PRECTL prc,
    _Out_ PWND *ppWnd)
{
    PLIVE_PROP Live;
    PWND pWnd;
    HWND hWnd;
    PDC pdc;
    INT Mode;

    /* Win32k's own drawing goes straight through, and so does the second copy below */
    if (UserIsEntered() || !LiveIsWindowDC(hdcDest, &Mode))
        return NULL;

    UserEnterExclusive();

    hWnd = IntWindowFromDC(hdcDest);
    pWnd = hWnd ? ValidateHwndNoErr(hWnd) : NULL;
    while (pWnd && pWnd->spwndParent && pWnd->spwndParent != UserGetDesktopWindow())
    {
        if (!(pWnd->style & WS_VISIBLE))
            pWnd = NULL;
        else
            pWnd = pWnd->spwndParent;
    }

    if (pWnd && (pWnd->state2 & WNDS2_PAWDESKTOP) &&
        (Live = UserGetProp(pWnd, AtomLive, TRUE)) && Live->hdc &&
        (pdc = DC_LockDc(hdcDest)))
    {
        IntLPtoDP(pdc, (PPOINTL)prc, 2);
        RECTL_vOffsetRect(prc,
                          pdc->ptlDCOrig.x - pWnd->rcWindow.left,
                          pdc->ptlDCOrig.y - pWnd->rcWindow.top);
        DC_UnlockDc(pdc);

        pdc = DC_LockDc(Live->hdc);
        if (pdc)
        {
            pdc->pdcattr->jStretchBltMode = Mode;
            DC_UnlockDc(pdc);
        }
        *ppWnd = pWnd;
        return Live->hdc;
    }

    UserLeave();
    return NULL;
}

static
VOID
LiveDone(
    _In_ PWND pWnd)
{
    PLIVE_PROP Live = UserGetProp(pWnd, AtomLive, TRUE);

    if (Live && !Live->Told)
        Live->Told = UserPostMessage(UserHMGetHandle(pWnd), WM_PAWLIVE_FRAME, 0, 0);
    UserLeave();
}

/**
 * @brief
 * The second copy of a BitBlt or StretchBlt. Its first one follows as usual.
 **/
VOID
FASTCALL
IntLiveStretchBlt(
    _In_ HDC hdcDest,
    _In_ INT x,
    _In_ INT y,
    _In_ INT cx,
    _In_ INT cy,
    _In_opt_ HDC hdcSrc,
    _In_ INT sx,
    _In_ INT sy,
    _In_ INT scx,
    _In_ INT scy,
    _In_ DWORD dwRop)
{
    RECTL rc = { x, y, x + cx, y + cy };
    PWND pWnd;
    HDC hdc;

    if (!hdcSrc || hdcSrc == hdcDest)
        return;
    hdc = LiveFind(hdcDest, &rc, &pWnd);
    if (!hdc)
        return;

    NtGdiStretchBlt(hdc, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
                    hdcSrc, sx, sy, scx, scy, dwRop, CLR_INVALID);
    LiveDone(pWnd);
}

/* The same for SetDIBitsToDevice */
VOID
FASTCALL
IntLiveSetDIBits(
    _In_ HDC hdcDest,
    _In_ INT x,
    _In_ INT y,
    _In_ DWORD cx,
    _In_ DWORD cy,
    _In_ INT sx,
    _In_ INT sy,
    _In_ DWORD StartScan,
    _In_ DWORD ScanLines,
    _In_ LPBYTE Bits,
    _In_ LPBITMAPINFO bmi,
    _In_ DWORD ColorUse,
    _In_ UINT cjMaxBits,
    _In_ UINT cjMaxInfo)
{
    RECTL rc = { x, y, x, y };
    PWND pWnd;
    HDC hdc = LiveFind(hdcDest, &rc, &pWnd);

    if (!hdc)
        return;

    NtGdiSetDIBitsToDeviceInternal(hdc, rc.left, rc.top, cx, cy, sx, sy, StartScan, ScanLines, Bits, bmi,
                                   ColorUse, cjMaxBits, cjMaxInfo, FALSE, NULL);
    LiveDone(pWnd);
}

/* The same for StretchDIBits */
VOID
FASTCALL
IntLiveStretchDIBits(
    _In_ HDC hdcDest,
    _In_ INT x,
    _In_ INT y,
    _In_ INT cx,
    _In_ INT cy,
    _In_ INT sx,
    _In_ INT sy,
    _In_ INT scx,
    _In_ INT scy,
    _In_opt_ LPBYTE Bits,
    _In_ LPBITMAPINFO bmi,
    _In_ DWORD ColorUse,
    _In_ DWORD dwRop,
    _In_ UINT cjMaxInfo,
    _In_ UINT cjMaxBits)
{
    RECTL rc = { x, y, x + cx, y + cy };
    PWND pWnd;
    HDC hdc = LiveFind(hdcDest, &rc, &pWnd);

    if (!hdc)
        return;

    NtGdiStretchDIBitsInternal(hdc, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, sx, sy, scx, scy,
                               Bits, bmi, ColorUse, dwRop, cjMaxInfo, cjMaxBits, NULL);
    LiveDone(pWnd);
}

/**
 * @brief
 * Copying from the back window's own DC gives what lies behind the icons too.
 * @return TRUE if it was done here, FALSE if the caller should copy as usual.
 **/
BOOL
FASTCALL
IntLiveRead(
    _In_ HDC hdcDest,
    _In_ INT x,
    _In_ INT y,
    _In_ INT cx,
    _In_ INT cy,
    _In_opt_ HDC hdcSrc,
    _In_ INT sx,
    _In_ INT sy)
{
    PLIVE_PROP Live;
    BOOL Ret = FALSE;
    PWND pWnd;
    HWND hWnd;

    if (!hdcSrc || UserIsEntered() || !LiveIsWindowDC(hdcSrc, NULL))
        return FALSE;

    UserEnterExclusive();
    hWnd = IntWindowFromDC(hdcSrc);
    pWnd = hWnd ? ValidateHwndNoErr(hWnd) : NULL;
    if (pWnd && (pWnd->state2 & WNDS2_PAWDESKTOP) &&
        pWnd->head.pti->ppi == PsGetCurrentProcessWin32Process() &&
        (Live = UserGetProp(pWnd, AtomLive, TRUE)) && Live->hdc)
    {
        Live->Told = FALSE;
        Ret = NtGdiBitBlt(hdcDest, x, y, cx, cy, Live->hdc, sx, sy, SRCCOPY, CLR_INVALID, 0);
    }
    UserLeave();
    return Ret;
}
