/*
 * PROJECT:     PawOS magnification.dll
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     What screen readers and magnifiers load to enlarge the screen
 *
 * PawOS can't enlarge the picture here yet, and says so: normal size and
 * normal colours can be set, anything else fails.
 */

#include <windef.h>
#include <winbase.h>
#include <winuser.h>

typedef struct { float transform[5][5]; } MAGCOLOREFFECT;
typedef struct { float v[3][3]; } MAGTRANSFORM;
typedef BOOL (CALLBACK *MagImageScalingCallback)(HWND);

static const MAGCOLOREFFECT NormalColours =
{ { { 1, 0, 0, 0, 0 }, { 0, 1, 0, 0, 0 }, { 0, 0, 1, 0, 0 }, { 0, 0, 0, 1, 0 }, { 0, 0, 0, 0, 1 } } };

static LONG Started;

static BOOL Fail(DWORD Error)
{
    SetLastError(Error);
    return FALSE;
}

/* Every call but MagInitialize needs a program that has started the DLL up */
#define NEED(x) do { if (!Started) return Fail(ERROR_INVALID_FUNCTION); if (!(x)) return Fail(ERROR_INVALID_PARAMETER); } while (0)

BOOL WINAPI MagInitialize(void)
{
    InterlockedIncrement(&Started);
    return TRUE;
}

BOOL WINAPI MagUninitialize(void)
{
    if (!Started)
        return Fail(ERROR_INVALID_FUNCTION);
    InterlockedDecrement(&Started);
    return TRUE;
}

static BOOL IsNormal(const MAGCOLOREFFECT *Effect)
{
    int i, k;
    for (i = 0; i < 5; i++)
        for (k = 0; k < 5; k++)
            if (Effect->transform[i][k] != NormalColours.transform[i][k])
                return FALSE;
    return TRUE;
}

BOOL WINAPI MagGetFullscreenColorEffect(MAGCOLOREFFECT *Effect)
{
    NEED(Effect);
    *Effect = NormalColours;
    return TRUE;
}

BOOL WINAPI MagSetFullscreenColorEffect(MAGCOLOREFFECT *Effect)
{
    NEED(Effect);
    return IsNormal(Effect) || Fail(ERROR_NOT_SUPPORTED);
}

BOOL WINAPI MagGetFullscreenTransform(float *Level, int *X, int *Y)
{
    NEED(Level && X && Y);
    *Level = 1;
    *X = *Y = 0;
    return TRUE;
}

BOOL WINAPI MagSetFullscreenTransform(float Level, int X, int Y)
{
    NEED(Level >= 1);
    return (Level == 1 && !X && !Y) || Fail(ERROR_NOT_SUPPORTED);
}

BOOL WINAPI MagSetFullscreenUseBitmapSmoothing(BOOL Use)
{
    return TRUE;
}

BOOL WINAPI MagSetLensUseBitmapSmoothing(HWND Window, BOOL Use)
{
    return TRUE;
}

BOOL WINAPI MagGetInputTransform(BOOL *Enabled, RECT *Source, RECT *Dest)
{
    NEED(Enabled && Source && Dest);
    *Enabled = FALSE;
    SetRectEmpty(Source);
    SetRectEmpty(Dest);
    return TRUE;
}

BOOL WINAPI MagSetInputTransform(BOOL Enabled, const RECT *Source, const RECT *Dest)
{
    NEED(!Enabled || (Source && Dest));
    return !Enabled || Fail(ERROR_NOT_SUPPORTED);
}

BOOL WINAPI MagShowSystemCursor(BOOL Show)
{
    NEED(TRUE);
    return Show || Fail(ERROR_NOT_SUPPORTED);
}

/* The rest is for the "Magnifier" window class, which isn't there: no window is one */

BOOL WINAPI MagGetColorEffect(HWND Window, MAGCOLOREFFECT *Effect)
{
    return Fail(ERROR_INVALID_WINDOW_HANDLE);
}

BOOL WINAPI MagSetColorEffect(HWND Window, MAGCOLOREFFECT *Effect)
{
    return Fail(ERROR_INVALID_WINDOW_HANDLE);
}

MagImageScalingCallback WINAPI MagGetImageScalingCallback(HWND Window)
{
    SetLastError(ERROR_INVALID_WINDOW_HANDLE);
    return NULL;
}

BOOL WINAPI MagSetImageScalingCallback(HWND Window, PVOID Callback)
{
    return Fail(ERROR_INVALID_WINDOW_HANDLE);
}

int WINAPI MagGetWindowFilterList(HWND Window, DWORD *Mode, int Count, HWND *List)
{
    SetLastError(ERROR_INVALID_WINDOW_HANDLE);
    return -1;
}

BOOL WINAPI MagSetWindowFilterList(HWND Window, DWORD Mode, int Count, HWND *List)
{
    return Fail(ERROR_INVALID_WINDOW_HANDLE);
}

BOOL WINAPI MagGetWindowSource(HWND Window, RECT *Rect)
{
    return Fail(ERROR_INVALID_WINDOW_HANDLE);
}

BOOL WINAPI MagSetWindowSource(HWND Window, RECT Rect)
{
    return Fail(ERROR_INVALID_WINDOW_HANDLE);
}

BOOL WINAPI MagGetWindowTransform(HWND Window, MAGTRANSFORM *Transform)
{
    return Fail(ERROR_INVALID_WINDOW_HANDLE);
}

BOOL WINAPI MagSetWindowTransform(HWND Window, MAGTRANSFORM *Transform)
{
    return Fail(ERROR_INVALID_WINDOW_HANDLE);
}
