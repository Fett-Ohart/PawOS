/*
 * PROJECT:     PawOS Win32k subsystem
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     How big everything on the screen is: 100 to 500 percent (96 to 480 dpi)
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * One number, gulSystemDpi, stands behind GetDeviceCaps(LOGPIXELSY), the system metrics, the system's
 * letters and GetDpiForSystem. It comes from HKCU\Control Panel\Desktop, "LogPixels" (REG_DWORD, like on
 * Windows). Without that value it is picked from the screen. The registry keeps every size and letter for
 * 96 dpi, so that changing the scale back and forth never makes anything drift.
 */

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserSysparams);

ULONG gulSystemDpi = USER_DEFAULT_SCREEN_DPI;

/* The steps that the settings offer: 100, 125, 150, 175, 200, 225, 250, 300, 350, 400, 450, 500 percent */
static const ULONG gaulSteps[] = { 96, 120, 144, 168, 192, 216, 240, 288, 336, 384, 432, 480 };

/* Windows keep at least this much room, counted in pixels of 96 dpi. Setup's pages need it. */
#define LEAST_LINES     600
#define LEAST_COLUMNS   800

INT
FASTCALL
UserScale(INT Pixels)
{
    return EngMulDiv(Pixels, gulSystemDpi, USER_DEFAULT_SCREEN_DPI);
}

static
BOOL
ScaleGetScreen(_Out_ PSIZE Size)
{
    if (!gpmdev || !gpmdev->ppdevGlobal)
        return FALSE;

    Size->cx = gpmdev->ppdevGlobal->gdiinfo.ulHorzRes;
    Size->cy = gpmdev->ppdevGlobal->gdiinfo.ulVertRes;
    return Size->cx > 0 && Size->cy > 0;
}

/* The largest step that still leaves room for a window */
static
ULONG
ScaleGetLargest(_In_ const SIZE *Size)
{
    ULONG i, Limit;

    Limit = min(EngMulDiv(Size->cy, USER_DEFAULT_SCREEN_DPI, LEAST_LINES),
                EngMulDiv(Size->cx, USER_DEFAULT_SCREEN_DPI, LEAST_COLUMNS));
    for (i = RTL_NUMBER_OF(gaulSteps) - 1; i > 0; --i)
    {
        if (gaulSteps[i] <= Limit)
            break;
    }
    return gaulSteps[i];
}

/* The longer side of the glass in centimeters, as the screen tells it. Zero if it doesn't. */
static
ULONG
ScaleGetCentimeters(VOID)
{
    struct
    {
        CM_FULL_RESOURCE_DESCRIPTOR Full;
        CM_MONITOR_DEVICE_DATA Monitor;
        UCHAR More[64];
    } Data;
    UCHAR Edid[256];
    WCHAR Path[128];
    HKEY hKey;
    ULONG i, Length, Side = 0;

    /* A graphics driver asked the screen */
    if (NT_SUCCESS(RegOpenKey(L"\\Registry\\Machine\\HARDWARE\\DEVICEMAP\\VIDEO", &hKey)))
    {
        Length = sizeof(Edid);
        if (NT_SUCCESS(RegQueryValue(hKey, L"ScreenEdid", REG_BINARY, Edid, &Length)) && Length >= 128)
            Side = max(Edid[21], Edid[22]);
        ZwClose(hKey);
        if (Side)
            return Side;
    }

    /* The PC's firmware asked it, and the boot loader wrote it down */
    for (i = 0; i < 8 && !Side; ++i)
    {
        RtlStringCbPrintfW(Path, sizeof(Path),
                           L"\\Registry\\Machine\\HARDWARE\\DESCRIPTION\\System\\MultifunctionAdapter\\%lu"
                           L"\\DisplayController\\0\\MonitorPeripheral\\0", i);
        if (!NT_SUCCESS(RegOpenKey(Path, &hKey)))
            continue;
        Length = sizeof(Data);
        if (NT_SUCCESS(RegQueryValue(hKey, L"Configuration Data", REG_FULL_RESOURCE_DESCRIPTOR, &Data, &Length)) &&
            Length >= FIELD_OFFSET(CM_FULL_RESOURCE_DESCRIPTOR, PartialResourceList) +
                      sizeof(CM_PARTIAL_RESOURCE_LIST) + 4 * sizeof(USHORT))
        {
            PCM_MONITOR_DEVICE_DATA Monitor = (PCM_MONITOR_DEVICE_DATA)(&Data.Full.PartialResourceList + 1);
            Side = max(Monitor->HorizontalScreenSize, Monitor->VerticalScreenSize) / 10;
        }
        ZwClose(hKey);
    }
    return Side;
}

/* From here on it is a television (40 inches), and people sit on the couch. Some of
 * them only tell their shape, as 160 x 90, and that lands on the right side as well. */
#define TV_CENTIMETERS  87

/* What suits this screen when nobody has chosen */
static
ULONG
ScaleGetRecommended(_In_ const SIZE *Size)
{
    LONG Lines = min(Size->cx, Size->cy);
    ULONG Dpi;

    if (ScaleGetCentimeters() >= TV_CENTIMETERS)
    {
        /* Everything is as big as on a 1280 x 720 screen, so it can be read from the couch */
        if (Lines >= 2000)
            Dpi = 288;
        else if (Lines >= 1400)
            Dpi = 192;
        else if (Lines >= 1000)
            Dpi = 144;
        else
            Dpi = 96;
    }
    else if (Lines >= 4000)
        Dpi = 384;
    else if (Lines >= 1700)
        Dpi = 192;
    else if (Lines >= 1500)
        Dpi = 144;
    else
        Dpi = 96;

    return min(Dpi, ScaleGetLargest(Size));
}

static
ULONG
ScaleStep(_In_ ULONG Dpi)
{
    ULONG i;

    for (i = 0; i < RTL_NUMBER_OF(gaulSteps) - 1; ++i)
    {
        if (gaulSteps[i] >= Dpi)
            break;
    }
    return i;
}

/* Reads the setting and the screen again. TRUE if everything has to change its size now. */
BOOL
FASTCALL
UserUpdateSystemDpi(VOID)
{
    PPDEVOBJ ppdev;
    ULONG i, Dpi = 0;
    SIZE Size;

    if (!RegReadUserSetting(L"Control Panel\\Desktop", L"LogPixels", REG_DWORD, &Dpi, sizeof(Dpi)))
        Dpi = 0;

    if (ScaleGetScreen(&Size))
    {
        if (Dpi < gaulSteps[0] || Dpi > gaulSteps[RTL_NUMBER_OF(gaulSteps) - 1])
            Dpi = ScaleGetRecommended(&Size);
        Dpi = min(Dpi, ScaleGetLargest(&Size));
    }
    else
    {
        /* No screen yet: this runs again as soon as there is one */
        Dpi = USER_DEFAULT_SCREEN_DPI;
    }

    if (gpmdev)
    {
        for (i = 0; i < gpmdev->cDev; ++i)
        {
            ppdev = gpmdev->dev[i].ppdev;
            ppdev->gdiinfo.ulLogPixelsX = Dpi;
            ppdev->gdiinfo.ulLogPixelsY = Dpi;
        }

        /* With several screens this is one more, for the picture of them all */
        if (gpmdev->ppdevGlobal)
        {
            gpmdev->ppdevGlobal->gdiinfo.ulLogPixelsX = Dpi;
            gpmdev->ppdevGlobal->gdiinfo.ulLogPixelsY = Dpi;
        }

        /* GetDeviceCaps reads these in user mode */
        GdiHandleTable->DevCaps.ulLogPixelsX = Dpi;
        GdiHandleTable->DevCaps.ulLogPixelsY = Dpi;
    }
    if (gpsi)
        gpsi->dmLogPixels = (WORD)Dpi;

    if (Dpi == gulSystemDpi)
        return FALSE;

    TRACE("The screen's scale goes from %lu to %lu dpi\n", gulSystemDpi, Dpi);
    gulSystemDpi = Dpi;
    StockFontsSetDpi(Dpi);
    return TRUE;
}

/* SPI_GETLOGICALDPIOVERRIDE and SPI_SETLOGICALDPIOVERRIDE count in steps from the recommended size */
INT
FASTCALL
UserGetScaleOverride(VOID)
{
    SIZE Size;

    if (!ScaleGetScreen(&Size))
        return 0;
    return (INT)ScaleStep(gulSystemDpi) - (INT)ScaleStep(ScaleGetRecommended(&Size));
}

BOOL
FASTCALL
UserSetScaleOverride(_In_ INT Steps)
{
    SIZE Size;
    INT Step;
    ULONG Dpi;

    if (!ScaleGetScreen(&Size))
        return FALSE;

    Step = (INT)ScaleStep(ScaleGetRecommended(&Size)) + Steps;
    if (Steps <= -(INT)RTL_NUMBER_OF(gaulSteps) || Steps >= (INT)RTL_NUMBER_OF(gaulSteps) ||
        Step < 0 || Step >= (INT)RTL_NUMBER_OF(gaulSteps) || gaulSteps[Step] > ScaleGetLargest(&Size))
    {
        return FALSE;
    }

    /* Zero means: whatever suits the screen, also the next one */
    Dpi = Steps ? gaulSteps[Step] : 0;
    return RegWriteUserSetting(L"Control Panel\\Desktop", L"LogPixels", REG_DWORD, &Dpi, sizeof(Dpi));
}

/* EOF */
