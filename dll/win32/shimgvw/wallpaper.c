/*
 * PROJECT:     ReactOS Picture and Fax Viewer
 * LICENSE:     GPL-2.0 (https://spdx.org/licenses/GPL-2.0)
 * PURPOSE:     "Set as Desktop Background" in the right-click menu of pictures
 */

#include "shimgvw.h"
#include <shlobj.h>

EXTERN_C HRESULT LoadImageFromPath(LPCWSTR Path, GpImage** ppImage);

/* The desktop only takes a bitmap, so the picture is kept as one with the user's files.
 * Display Properties uses the same file and the same registry values. */
static BOOL
SaveAsBitmap(PCWSTR Source, PCWSTR Target)
{
    static const CLSID BmpEncoder =
        { 0x557cf400, 0x1a04, 0x11d3, { 0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e } };
    struct GdiplusStartupInput Input = { 1 };
    ULONG_PTR Token;
    GpImage *Image = NULL;
    BOOL Ret = FALSE;

    if (GdiplusStartup(&Token, &Input, NULL) != Ok)
        return FALSE;

    /* This loader also turns phone photos upright */
    if (SUCCEEDED(LoadImageFromPath(Source, &Image)) && Image)
    {
        Ret = GdipSaveImageToFile(Image, Target, &BmpEncoder, NULL) == Ok;
        GdipDisposeImage(Image);
    }

    GdiplusShutdown(Token);
    return Ret;
}

static VOID
SetDesktopString(HKEY hKey, PCWSTR Name, PCWSTR Value)
{
    RegSetValueExW(hKey, Name, 0, REG_SZ, (const BYTE*)Value, (lstrlenW(Value) + 1) * sizeof(WCHAR));
}

VOID WINAPI
ImageView_SetWallpaperW(HWND hwnd, HINSTANCE hInst, LPCWSTR path, int nShow)
{
    WCHAR szBitmap[MAX_PATH], szSource[MAX_PATH];
    HRESULT hrCoInit;
    HKEY hKey;

    StringCchCopyW(szSource, _countof(szSource), path);
    PathUnquoteSpacesW(szSource);

    hrCoInit = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    /* Started from a disc, the user's folder can't be written to; then the temporary one has to do */
    if ((FAILED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA | CSIDL_FLAG_CREATE, NULL, 0, szBitmap)) ||
         !PathAppendW(szBitmap, L"Wallpaper1.bmp") ||
         !SaveAsBitmap(szSource, szBitmap)) &&
        (!GetTempPathW(_countof(szBitmap), szBitmap) ||
         !PathAppendW(szBitmap, L"Wallpaper1.bmp") ||
         !SaveAsBitmap(szSource, szBitmap)))
    {
        ErrorBox(hwnd, ERROR_INVALID_DATA);
    }
    else if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", 0, KEY_SET_VALUE, &hKey) == ERROR_SUCCESS)
    {
        SetDesktopString(hKey, L"ConvertedWallpaper", szSource);
        SetDesktopString(hKey, L"OriginalWallpaper", szBitmap);
        /* Fill the screen, whatever the picture's shape */
        SetDesktopString(hKey, L"TileWallpaper", L"0");
        SetDesktopString(hKey, L"WallpaperStyle", L"10");
        RegCloseKey(hKey);

        SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, szBitmap, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
    }

    if (SUCCEEDED(hrCoInit))
        CoUninitialize();
}
