/*
 * PROJECT:     PawOS uxtheme
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tell programs whether a dark look is on
 *
 * Windows 10 keeps the answer in the registry (Themes\Personalize, AppsUseLightTheme),
 * where Firefox, Chromium and Qt programs read it, and behind functions of uxtheme that
 * have only a number (LibreOffice, Notepad++). We have no separate dark switch: a look is
 * dark if the colour of its windows is.
 */

#include "uxthemep.h"

#include <winreg.h>

static const WCHAR PersonalizeKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
static const WCHAR DarkAllowedProp[] = L"ux_DarkAllowed";

static int g_PreferredAppMode; /* 0 default, 1 allow dark, 2 force dark, 3 force light */

static BOOL
UXTHEME_LookIsDark(void)
{
    COLORREF Color = GetSysColor(COLOR_WINDOW);

    return GetRValue(Color) * 299 + GetGValue(Color) * 587 + GetBValue(Color) * 114 < 128 * 1000;
}

static BOOL
UXTHEME_ReadDark(LPCWSTR ValueName)
{
    HKEY hKey;
    DWORD Type, Light, Size = sizeof(Light);
    LONG Error;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, PersonalizeKey, 0, KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS)
    {
        Error = RegQueryValueExW(hKey, ValueName, NULL, &Type, (LPBYTE)&Light, &Size);
        RegCloseKey(hKey);
        if (Error == ERROR_SUCCESS && Type == REG_DWORD)
            return !Light;
    }
    return UXTHEME_LookIsDark();
}

/* After the user chose another look */
void
UXTHEME_SaveDarkMode(void)
{
    HKEY hKey;
    DWORD Light = !UXTHEME_LookIsDark();

    if (RegCreateKeyExW(HKEY_CURRENT_USER, PersonalizeKey, 0, NULL, 0, KEY_SET_VALUE,
                        NULL, &hKey, NULL) != ERROR_SUCCESS)
    {
        return;
    }
    RegSetValueExW(hKey, L"AppsUseLightTheme", 0, REG_DWORD, (LPBYTE)&Light, sizeof(Light));
    RegSetValueExW(hKey, L"SystemUsesLightTheme", 0, REG_DWORD, (LPBYTE)&Light, sizeof(Light));
    RegCloseKey(hKey);

    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)L"ImmersiveColorSet",
                        SMTO_ABORTIFHUNG, 1000, NULL);
}

/* 104 */
void WINAPI
RefreshImmersiveColorPolicyState(void)
{
    /* We always read the registry, there is nothing to refresh */
}

/* 106 */
BOOL WINAPI
GetIsImmersiveColorUsingHighContrast(int CacheMode)
{
    HIGHCONTRASTW HighContrast = { sizeof(HighContrast) };

    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(HighContrast), &HighContrast, 0) &&
           (HighContrast.dwFlags & HCF_HIGHCONTRASTON);
}

/* 132 */
BOOL WINAPI
ShouldAppsUseDarkMode(void)
{
    return UXTHEME_ReadDark(L"AppsUseLightTheme");
}

/* 133 */
BOOL WINAPI
AllowDarkModeForWindow(HWND hWnd, BOOL Allow)
{
    BOOL Old = GetPropW(hWnd, DarkAllowedProp) != NULL;

    if (Allow)
        SetPropW(hWnd, DarkAllowedProp, (HANDLE)1);
    else
        RemovePropW(hWnd, DarkAllowedProp);
    return Old;
}

/* 135 */
int WINAPI
SetPreferredAppMode(int Mode)
{
    return InterlockedExchange((LONG *)&g_PreferredAppMode, Mode);
}

/* 136 */
void WINAPI
FlushMenuThemes(void)
{
    /* Our menus take their colours from the look each time they open */
}

/* 137 */
BOOL WINAPI
IsDarkModeAllowedForWindow(HWND hWnd)
{
    return GetPropW(hWnd, DarkAllowedProp) != NULL;
}

/* 138 */
BOOL WINAPI
ShouldSystemUseDarkMode(void)
{
    return UXTHEME_ReadDark(L"SystemUsesLightTheme");
}

/* 139 */
BOOL WINAPI
IsDarkModeAllowedForApp(void)
{
    return g_PreferredAppMode == 1 || g_PreferredAppMode == 2;
}
