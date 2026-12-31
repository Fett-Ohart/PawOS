/*
 * PROJECT:     ReactOS Display Control Panel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Puts high contrast on, and the old look back afterwards
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Winlogon starts it with "rundll32 desk.cpl,HighContrast" when the switch in
 * Accessibility Options or the shortcut was used. High contrast is the classic look
 * with one of its four High Contrast color schemes.
 */

#include "desk.h"
#include <uxtheme.h>
#include <shlwapi.h>

static const WCHAR g_ContrastKey[] = L"Control Panel\\Accessibility\\HighContrast";
static const WCHAR g_BeforeKey[] = L"Control Panel\\Accessibility\\HighContrast\\Before";
static const WCHAR g_NewSchemes[] = L"Control Panel\\Appearance\\New Schemes";
static const WCHAR g_DefaultScheme[] = L"6"; /* High Contrast Black */

/* The values of Control Panel\Desktop that belong to the wallpaper */
static const PCWSTR g_WallpaperValues[] =
{
    L"Wallpaper", L"WallpaperStyle", L"TileWallpaper", L"ConvertedWallpaper", L"OriginalWallpaper"
};

static VOID
CopyString(PCWSTR pszFromKey, PCWSTR pszFrom, PCWSTR pszToKey, PCWSTR pszTo)
{
    WCHAR szValue[MAX_PATH] = L"";
    DWORD cb = sizeof(szValue);

    if (SHGetValueW(HKEY_CURRENT_USER, pszFromKey, pszFrom, NULL, szValue, &cb) == ERROR_SUCCESS)
        SHSetValueW(HKEY_CURRENT_USER, pszToKey, pszTo, REG_SZ, szValue, (lstrlenW(szValue) + 1) * sizeof(WCHAR));
    else
        SHDeleteValueW(HKEY_CURRENT_USER, pszToKey, pszTo);
}

static VOID
SaveString(PCWSTR pszName, PCWSTR pszValue)
{
    SHSetValueW(HKEY_CURRENT_USER, g_BeforeKey, pszName, REG_SZ, pszValue, (lstrlenW(pszValue) + 1) * sizeof(WCHAR));
}

static BOOL
LoadSaved(PCWSTR pszName, PWSTR pszValue)
{
    DWORD cb = MAX_PATH * sizeof(WCHAR);

    pszValue[0] = UNICODE_NULL;
    return SHGetValueW(HKEY_CURRENT_USER, g_BeforeKey, pszName, NULL, pszValue, &cb) == ERROR_SUCCESS && pszValue[0];
}

static VOID
SaveLook(PCOLOR_SCHEME pScheme)
{
    WCHAR szFile[MAX_PATH], szColor[MAX_PATH], szSize[MAX_PATH];
    UINT i;

    if (SUCCEEDED(GetCurrentThemeName(szFile, _countof(szFile), szColor, _countof(szColor), szSize, _countof(szSize))))
    {
        SaveString(L"ThemeFile", szFile);
        SaveString(L"ThemeColor", szColor);
        SaveString(L"ThemeSize", szSize);
    }
    CopyString(g_NewSchemes, L"SelectedStyle", g_BeforeKey, L"SelectedStyle");
    for (i = 0; i < _countof(g_WallpaperValues); i++)
        CopyString(L"Control Panel\\Desktop", g_WallpaperValues[i], g_BeforeKey, g_WallpaperValues[i]);

    /* Last, because it says that everything else is there */
    SHSetValueW(HKEY_CURRENT_USER, g_BeforeKey, L"Scheme", REG_BINARY, pScheme, sizeof(*pScheme));
}

/* Which of the classic color schemes to use: the one with the name that was chosen in Accessibility Options */
static VOID
FindContrastScheme(PWSTR pszStyle, UINT cchStyle)
{
    WCHAR szWanted[128], szName[128], szKey[16], szPath[MAX_PATH];
    DWORD cb = sizeof(szWanted), i;
    HKEY hKey;

    StringCchCopyW(pszStyle, cchStyle, g_DefaultScheme);
    if (SHGetValueW(HKEY_CURRENT_USER, g_ContrastKey, L"High Contrast Scheme", NULL, szWanted, &cb) != ERROR_SUCCESS ||
        RegOpenKeyExW(HKEY_CURRENT_USER, g_NewSchemes, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
    {
        return;
    }

    for (i = 0; RegEnumKeyW(hKey, i, szKey, _countof(szKey)) == ERROR_SUCCESS; i++)
    {
        StringCchPrintfW(szPath, _countof(szPath), L"%s\\%s", g_NewSchemes, szKey);
        cb = sizeof(szName);
        if (SHGetValueW(HKEY_CURRENT_USER, szPath, L"LegacyName", NULL, szName, &cb) == ERROR_SUCCESS &&
            !_wcsicmp(szName, szWanted))
        {
            StringCchCopyW(pszStyle, cchStyle, szKey);
            break;
        }
    }
    RegCloseKey(hKey);
}

/* Whoever had large letters still needs them, now more than ever */
static VOID
KeepLarger(PLOGFONTW plfNew, const LOGFONTW *plfOld)
{
    if (abs(plfOld->lfHeight) > abs(plfNew->lfHeight))
        plfNew->lfHeight = -abs(plfOld->lfHeight);
}

static VOID
TurnOn(PTHEME pThemes)
{
    THEME_SELECTION Selection;
    COLOR_SCHEME Before, Scheme;
    WCHAR szStyle[16];
    DWORD cb = sizeof(Before);
    BOOL bAgain;
    INT i;

    /* Already on, and only another color scheme was chosen? */
    bAgain = SHGetValueW(HKEY_CURRENT_USER, g_BeforeKey, L"Scheme", NULL, &Before, &cb) == ERROR_SUCCESS &&
             cb == sizeof(Before);
    if (!bAgain)
    {
        if (!LoadCurrentScheme(&Before))
            return;
        SaveLook(&Before);
    }

    FindContrastScheme(szStyle, _countof(szStyle));
    SHSetValueW(HKEY_CURRENT_USER, g_NewSchemes, L"SelectedStyle", REG_SZ, szStyle, (lstrlenW(szStyle) + 1) * sizeof(WCHAR));

    Scheme = Before;
    if (!GetActiveClassicTheme(pThemes, &Selection) || !Selection.Color || !Selection.Size ||
        !LoadSchemeFromReg(&Scheme, &Selection))
    {
        return;
    }

    for (i = 0; i < NUM_FONTS; i++)
        KeepLarger(SchemeGetFont(&Scheme, i), SchemeGetFont(&Before, i));
    Scheme.ncMetrics.iCaptionHeight = max(Scheme.ncMetrics.iCaptionHeight, abs(Scheme.ncMetrics.lfCaptionFont.lfHeight) + 7);
    Scheme.ncMetrics.iCaptionWidth = Scheme.ncMetrics.iCaptionHeight;
    Scheme.ncMetrics.iMenuHeight = max(Scheme.ncMetrics.iMenuHeight, abs(Scheme.ncMetrics.lfMenuFont.lfHeight) + 7);
    Scheme.ncMetrics.iScrollWidth = max(Scheme.ncMetrics.iScrollWidth, Before.ncMetrics.iScrollWidth);
    Scheme.ncMetrics.iScrollHeight = max(Scheme.ncMetrics.iScrollHeight, Before.ncMetrics.iScrollHeight);
    Scheme.Effects.bMenuFade = FALSE;
    Scheme.Effects.bDropShadow = FALSE;

    ActivateTheme(&Selection);
    ApplyScheme(&Scheme, &Selection);

    /* Letters on a picture are hard to read */
    SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, L"", SPIF_UPDATEINIFILE);
}

static VOID
TurnOff(PTHEME pThemes)
{
    WCHAR szFile[MAX_PATH], szColor[MAX_PATH], szSize[MAX_PATH], szWallpaper[MAX_PATH];
    THEME_SELECTION Selection;
    COLOR_SCHEME Scheme;
    DWORD cb = sizeof(Scheme);
    BOOL bOk = FALSE;
    UINT i;

    if (SHGetValueW(HKEY_CURRENT_USER, g_BeforeKey, L"Scheme", NULL, &Scheme, &cb) != ERROR_SUCCESS ||
        cb != sizeof(Scheme))
    {
        /* Somebody already chose another look */
        return;
    }

    CopyString(g_BeforeKey, L"SelectedStyle", g_NewSchemes, L"SelectedStyle");

    if (LoadSaved(L"ThemeFile", szFile))
    {
        LoadSaved(L"ThemeColor", szColor);
        LoadSaved(L"ThemeSize", szSize);
        bOk = FindOrAppendTheme(pThemes, szFile, szColor, szSize, &Selection) &&
              Selection.Color && Selection.Size && ActivateTheme(&Selection);
    }
    if (!bOk && GetActiveClassicTheme(pThemes, &Selection))
        ActivateTheme(&Selection);

    ApplyScheme(&Scheme, &Selection);

    /* After the theme, which may have brought its own */
    for (i = 0; i < _countof(g_WallpaperValues); i++)
        CopyString(g_BeforeKey, g_WallpaperValues[i], L"Control Panel\\Desktop", g_WallpaperValues[i]);
    LoadSaved(L"Wallpaper", szWallpaper);
    SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, szWallpaper, SPIF_UPDATEINIFILE);

    SHDeleteKeyW(HKEY_CURRENT_USER, g_BeforeKey);
}

/*
 * Somebody chose another look themselves: that one stays, and high contrast is over
 */
VOID
LeaveHighContrast(VOID)
{
    HIGHCONTRASTW Contrast = { sizeof(Contrast) };

    if (!SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(Contrast), &Contrast, 0) ||
        !(Contrast.dwFlags & HCF_HIGHCONTRASTON))
    {
        return;
    }

    SHDeleteKeyW(HKEY_CURRENT_USER, g_BeforeKey);
    Contrast.dwFlags &= ~HCF_HIGHCONTRASTON;
    SystemParametersInfoW(SPI_SETHIGHCONTRAST, sizeof(Contrast), &Contrast, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
}

VOID WINAPI
HighContrast(HWND hwnd, HINSTANCE hInst, LPSTR pszCmdLine, INT nCmdShow)
{
    HIGHCONTRASTW Contrast = { sizeof(Contrast) };
    WCHAR szFlags[16];
    PTHEME pThemes;
    HANDLE hMutex;

    /* Two quick presses start us twice: one after the other, and the last one finds the truth */
    hMutex = CreateMutexW(NULL, FALSE, L"PawOSHighContrast");
    if (hMutex)
        WaitForSingleObject(hMutex, 30000);

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(Contrast), &Contrast, 0))
    {
        pThemes = LoadThemes();
        if (pThemes)
        {
            if (Contrast.dwFlags & HCF_HIGHCONTRASTON)
                TurnOn(pThemes);
            else
                TurnOff(pThemes);
            CleanupThemes(pThemes);

            /* The colors are remembered for the next time. So the switch must be too, even if
             * only the shortcut turned it. */
            StringCchPrintfW(szFlags, _countof(szFlags), L"%lu", Contrast.dwFlags);
            SHSetValueW(HKEY_CURRENT_USER, g_ContrastKey, L"Flags", REG_SZ, szFlags,
                        (lstrlenW(szFlags) + 1) * sizeof(WCHAR));
        }
        /* The new colors came one after the other */
        RedrawWindow(NULL, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
    }
    CoUninitialize();

    if (hMutex)
    {
        ReleaseMutex(hMutex);
        CloseHandle(hMutex);
    }
}
