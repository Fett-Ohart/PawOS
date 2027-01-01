/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Display Control Panel
 * PURPOSE:         Settings property page
 * PROGRAMMERS:     Trevor McCort (lycan359@gmail.com)
 *                  Hervé Poussineau (hpoussin@reactos.org)
 */

#include "desk.h"

typedef struct _SETTINGS_DATA
{
    PDISPLAY_DEVICE_ENTRY DisplayDeviceList;
    PDISPLAY_DEVICE_ENTRY CurrentDisplayDevice;
    HBITMAP hSpectrumBitmaps[NUM_SPECTRUM_BITMAPS];
    int cxSource[NUM_SPECTRUM_BITMAPS];
    int cySource[NUM_SPECTRUM_BITMAPS];
    INT iScale;     /* the size of everything now, in steps from the recommended one */
} SETTINGS_DATA, *PSETTINGS_DATA;

typedef struct _TIMEOUTDATA
{
    TCHAR szRawBuffer[256];
    TCHAR szCookedBuffer[256];
    INT nTimeout;
} TIMEOUTDATA, *PTIMEOUTDATA;

/* The size of everything. win32ss/user/ntuser/scale.c has the same steps and the same limit. */
#ifndef SPI_GETLOGICALDPIOVERRIDE
#define SPI_GETLOGICALDPIOVERRIDE 0x009E
#define SPI_SETLOGICALDPIOVERRIDE 0x009F
#endif
static const UINT g_ScaleSteps[] = { 100, 125, 150, 175, 200, 225, 250, 300, 350, 400, 450, 500 };

static VOID
InitScale(IN HWND hwndDlg, IN PSETTINGS_DATA pData)
{
    HWND hCombo = GetDlgItem(hwndDlg, IDC_SETTINGS_SCALE);
    INT cx = GetSystemMetrics(SM_CXSCREEN), cy = GetSystemMetrics(SM_CYSCREEN), dpi, i, iNow = 0, iItem;
    WCHAR szFormat[64], szText[64];
    HDC hDC = GetDC(NULL);

    dpi = GetDeviceCaps(hDC, LOGPIXELSY);
    ReleaseDC(NULL, hDC);
    for (i = 0; i < (INT)_countof(g_ScaleSteps); i++)
    {
        if ((INT)g_ScaleSteps[i] * 96 <= dpi * 100)
            iNow = i;
    }

    pData->iScale = 0;
    if (!SystemParametersInfoW(SPI_GETLOGICALDPIOVERRIDE, 0, &pData->iScale, 0))
        EnableWindow(hCombo, FALSE);

    SendMessageW(hCombo, CB_RESETCONTENT, 0, 0);
    for (i = 0; i < (INT)_countof(g_ScaleSteps); i++)
    {
        /* a window needs 800 x 600 of the usual pixels */
        if (i > iNow && (cx * 100 / (INT)g_ScaleSteps[i] < 800 || cy * 100 / (INT)g_ScaleSteps[i] < 600))
            break;
        LoadStringW(hApplet, i - iNow + pData->iScale == 0 ? IDS_SCALE_RECOMMENDED : IDS_SCALE_PERCENT,
                    szFormat, _countof(szFormat));
        StringCchPrintfW(szText, _countof(szText), szFormat, g_ScaleSteps[i]);
        iItem = (INT)SendMessageW(hCombo, CB_ADDSTRING, 0, (LPARAM)szText);
        SendMessageW(hCombo, CB_SETITEMDATA, iItem, i - iNow + pData->iScale);
        if (i == iNow)
            SendMessageW(hCombo, CB_SETCURSEL, iItem, 0);
    }
}

static VOID
ApplyScale(IN HWND hwndDlg, IN PSETTINGS_DATA pData)
{
    HWND hCombo = GetDlgItem(hwndDlg, IDC_SETTINGS_SCALE);
    INT iItem = (INT)SendMessageW(hCombo, CB_GETCURSEL, 0, 0), iScale;

    if (iItem == CB_ERR)
        return;
    iScale = (INT)SendMessageW(hCombo, CB_GETITEMDATA, iItem, 0);
    if (iScale != pData->iScale && SystemParametersInfoW(SPI_SETLOGICALDPIOVERRIDE, iScale, NULL, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE))
    {
        /* pointers come in more than one size, too */
        SystemParametersInfoW(SPI_SETCURSORS, 0, NULL, SPIF_SENDCHANGE);
        pData->iScale = iScale;
    }
}

static VOID
UpdateDisplay(IN HWND hwndDlg, PSETTINGS_DATA pData, IN BOOL bUpdateThumb)
{
    TCHAR Buffer[64];
    TCHAR Pixel[64];
    DWORD index;

    LoadString(hApplet, IDS_PIXEL, Pixel, _countof(Pixel));
    _stprintf(Buffer, Pixel, pData->CurrentDisplayDevice->CurrentSettings->dmPelsWidth, pData->CurrentDisplayDevice->CurrentSettings->dmPelsHeight, Pixel);
    SendDlgItemMessage(hwndDlg, IDC_SETTINGS_RESOLUTION_TEXT, WM_SETTEXT, 0, (LPARAM)Buffer);

    for (index = 0; index < pData->CurrentDisplayDevice->ResolutionsCount; index++)
    {
        if (pData->CurrentDisplayDevice->Resolutions[index].dmPelsWidth == pData->CurrentDisplayDevice->CurrentSettings->dmPelsWidth &&
            pData->CurrentDisplayDevice->Resolutions[index].dmPelsHeight == pData->CurrentDisplayDevice->CurrentSettings->dmPelsHeight)
        {
            if (bUpdateThumb)
                SendDlgItemMessage(hwndDlg, IDC_SETTINGS_RESOLUTION, TBM_SETPOS, TRUE, index);
            break;
        }
    }
    if (LoadString(hApplet, (2900 + pData->CurrentDisplayDevice->CurrentSettings->dmBitsPerPel), Buffer, _countof(Buffer)))
        SendDlgItemMessage(hwndDlg, IDC_SETTINGS_BPP, CB_SELECTSTRING, (WPARAM)-1, (LPARAM)Buffer);

    /* Another size may move the other monitors */
    if (pData->DisplayDeviceList->Flink)
        MultiMonRefresh(hwndDlg, pData->DisplayDeviceList, pData->CurrentDisplayDevice);
}

static int
CompareSettings(PSETTINGS_ENTRY Entry, DWORD dmPelsWidth, DWORD dmPelsHeight,
                DWORD dmBitsPerPel, DWORD dmDisplayFrequency)
{
    if (Entry->dmPelsWidth  == dmPelsWidth  &&
        Entry->dmPelsHeight == dmPelsHeight &&
        Entry->dmBitsPerPel == dmBitsPerPel &&
        Entry->dmDisplayFrequency == dmDisplayFrequency)
    {
        return 0;
    }
    else
    if ((Entry->dmPelsWidth  < dmPelsWidth) ||
        (Entry->dmPelsWidth == dmPelsWidth && Entry->dmPelsHeight < dmPelsHeight) ||
        (Entry->dmPelsWidth == dmPelsWidth && Entry->dmPelsHeight == dmPelsHeight &&
         Entry->dmBitsPerPel < dmBitsPerPel))
    {
        return 1;
    }
    return -1;
}

static PSETTINGS_ENTRY
GetPossibleSettings(IN LPCTSTR DeviceName, OUT DWORD* pSettingsCount, OUT PSETTINGS_ENTRY* CurrentSettings)
{
    DEVMODE devmode;
    DWORD NbSettings = 0;
    DWORD iMode = 0;
    DWORD dwFlags = 0;
    PSETTINGS_ENTRY Settings = NULL;
    PSETTINGS_ENTRY Current;
    DWORD bpp, xres, yres;
    DWORD curDispFreq;

    /* Get current settings */
    *CurrentSettings = NULL;
    /* List all settings */
    devmode.dmSize = (WORD)sizeof(devmode);
    devmode.dmDriverExtra = 0;

    if (!EnumDisplaySettingsEx(DeviceName, ENUM_CURRENT_SETTINGS, &devmode, dwFlags))
        return NULL;

    bpp = devmode.dmBitsPerPel;
    xres = devmode.dmPelsWidth;
    yres = devmode.dmPelsHeight;
    curDispFreq = devmode.dmDisplayFrequency;

    if (devmode.dmPelsWidth == 0)
    {
        /* This monitor isn't used yet: the most common speed, or else the fastest one */
        for (iMode = 0; EnumDisplaySettingsEx(DeviceName, iMode, &devmode, dwFlags); iMode++)
        {
            if (curDispFreq != 60)
                curDispFreq = (devmode.dmDisplayFrequency == 60) ? 60 : max(curDispFreq, devmode.dmDisplayFrequency);
        }
        iMode = 0;
    }

    while (EnumDisplaySettingsEx(DeviceName, iMode, &devmode, dwFlags))
    {
        iMode++;

        if (devmode.dmPelsWidth < 640 ||
            devmode.dmPelsHeight < 480 ||
            devmode.dmDisplayFrequency != curDispFreq ||
            (devmode.dmBitsPerPel != 4 &&
             devmode.dmBitsPerPel != 8 &&
             devmode.dmBitsPerPel != 16 &&
             devmode.dmBitsPerPel != 24 &&
             devmode.dmBitsPerPel != 32))
        {
            continue;
        }

        Current = HeapAlloc(GetProcessHeap(), 0, sizeof(SETTINGS_ENTRY));
        if (Current != NULL)
        {
            /* Sort resolutions by increasing height, and BPP */
            PSETTINGS_ENTRY Previous = NULL;
            PSETTINGS_ENTRY Next = Settings;
            Current->dmPelsWidth = devmode.dmPelsWidth;
            Current->dmPelsHeight = devmode.dmPelsHeight;
            Current->dmBitsPerPel = devmode.dmBitsPerPel;
            Current->dmDisplayFrequency = devmode.dmDisplayFrequency;
            while (Next != NULL &&
                   CompareSettings(Next, devmode.dmPelsWidth,
                                   devmode.dmPelsHeight, devmode.dmBitsPerPel,
                                   devmode.dmDisplayFrequency) > 0)
            {
                Previous = Next;
                Next = Next->Flink;
            }
            Current->Blink = Previous;
            Current->Flink = Next;
            if (Previous == NULL)
                Settings = Current;
            else
                Previous->Flink = Current;
            if (Next != NULL)
                Next->Blink = Current;
            if (devmode.dmPelsWidth == xres && devmode.dmPelsHeight == yres && devmode.dmBitsPerPel == bpp)
            {
                *CurrentSettings = Current;
            }
            NbSettings++;
        }
    }

    *pSettingsCount = NbSettings;
    return Settings;
}

static BOOL
AddDisplayDevice(IN PSETTINGS_DATA pData, IN const DISPLAY_DEVICE *DisplayDevice)
{
    PDISPLAY_DEVICE_ENTRY newEntry = NULL;
    LPTSTR description = NULL;
    LPTSTR name = NULL;
    LPTSTR key = NULL;
    LPTSTR devid = NULL;
    SIZE_T descriptionSize, nameSize, keySize, devidSize;
    PSETTINGS_ENTRY Current;
    PDISPLAY_DEVICE_ENTRY *Last;
    DWORD ResolutionsCount = 1;
    DWORD i;

    newEntry = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(DISPLAY_DEVICE_ENTRY));
    if (!newEntry) goto ByeBye;

    newEntry->Settings = GetPossibleSettings(DisplayDevice->DeviceName, &newEntry->SettingsCount, &newEntry->CurrentSettings);
    if (!newEntry->Settings) goto ByeBye;

    if (!newEntry->CurrentSettings)
    {
        /* Not used yet: the biggest and most colorful one is the last one */
        newEntry->CurrentSettings = newEntry->Settings;
        while (newEntry->CurrentSettings->Flink)
            newEntry->CurrentSettings = newEntry->CurrentSettings->Flink;
    }

    newEntry->InitialSettings.dmPelsWidth = newEntry->CurrentSettings->dmPelsWidth;
    newEntry->InitialSettings.dmPelsHeight = newEntry->CurrentSettings->dmPelsHeight;
    newEntry->InitialSettings.dmBitsPerPel = newEntry->CurrentSettings->dmBitsPerPel;
    newEntry->InitialSettings.dmDisplayFrequency = newEntry->CurrentSettings->dmDisplayFrequency;

    /* Count different resolutions */
    for (Current = newEntry->Settings; Current != NULL; Current = Current->Flink)
    {
        if (Current->Flink != NULL &&
            ((Current->dmPelsWidth != Current->Flink->dmPelsWidth) ||
             (Current->dmPelsHeight != Current->Flink->dmPelsHeight)))
        {
            ResolutionsCount++;
        }
    }

    newEntry->Resolutions = HeapAlloc(GetProcessHeap(), 0, ResolutionsCount * sizeof(RESOLUTION_INFO));
    if (!newEntry->Resolutions) goto ByeBye;

    newEntry->ResolutionsCount = ResolutionsCount;

    /* Fill resolutions infos */
    for (Current = newEntry->Settings, i = 0; Current != NULL; Current = Current->Flink)
    {
        if (Current->Flink == NULL ||
            (Current->Flink != NULL &&
            ((Current->dmPelsWidth != Current->Flink->dmPelsWidth) ||
             (Current->dmPelsHeight != Current->Flink->dmPelsHeight))))
        {
            newEntry->Resolutions[i].dmPelsWidth = Current->dmPelsWidth;
            newEntry->Resolutions[i].dmPelsHeight = Current->dmPelsHeight;
            i++;
        }
    }
    descriptionSize = (_tcslen(DisplayDevice->DeviceString) + 1) * sizeof(TCHAR);
    description = HeapAlloc(GetProcessHeap(), 0, descriptionSize);
    if (!description) goto ByeBye;

    nameSize = (_tcslen(DisplayDevice->DeviceName) + 1) * sizeof(TCHAR);
    name = HeapAlloc(GetProcessHeap(), 0, nameSize);
    if (!name) goto ByeBye;

    keySize = (_tcslen(DisplayDevice->DeviceKey) + 1) * sizeof(TCHAR);
    key = HeapAlloc(GetProcessHeap(), 0, keySize);
    if (!key) goto ByeBye;

    devidSize = (_tcslen(DisplayDevice->DeviceID) + 1) * sizeof(TCHAR);
    devid = HeapAlloc(GetProcessHeap(), 0, devidSize);
    if (!devid) goto ByeBye;

    memcpy(description, DisplayDevice->DeviceString, descriptionSize);
    memcpy(name, DisplayDevice->DeviceName, nameSize);
    memcpy(key, DisplayDevice->DeviceKey, keySize);
    memcpy(devid, DisplayDevice->DeviceID, devidSize);
    newEntry->DeviceDescription = description;
    newEntry->DeviceName = name;
    newEntry->DeviceKey = key;
    newEntry->DeviceID = devid;
    newEntry->DeviceStateFlags = DisplayDevice->StateFlags;
    MultiMonLoad(newEntry);

    /* The first one gets the number 1 */
    for (Last = &pData->DisplayDeviceList; *Last; Last = &(*Last)->Flink);
    *Last = newEntry;
    return TRUE;

ByeBye:
    if (newEntry != NULL)
    {
        if (newEntry->Settings != NULL)
        {
            Current = newEntry->Settings;
            while (Current != NULL)
            {
                PSETTINGS_ENTRY Next = Current->Flink;
                HeapFree(GetProcessHeap(), 0, Current);
                Current = Next;
            }
        }
        if (newEntry->Resolutions != NULL)
            HeapFree(GetProcessHeap(), 0, newEntry->Resolutions);
        HeapFree(GetProcessHeap(), 0, newEntry);
    }
    if (description != NULL)
        HeapFree(GetProcessHeap(), 0, description);
    if (name != NULL)
        HeapFree(GetProcessHeap(), 0, name);
    if (key != NULL)
        HeapFree(GetProcessHeap(), 0, key);
    return FALSE;
}

static VOID
OnDisplayDeviceChanged(IN HWND hwndDlg, IN PSETTINGS_DATA pData, IN PDISPLAY_DEVICE_ENTRY pDeviceEntry)
{
    PSETTINGS_ENTRY Current;
    DWORD index;

    pData->CurrentDisplayDevice = pDeviceEntry; /* Update variable */

    /* Fill color depths combo box */
    SendDlgItemMessage(hwndDlg, IDC_SETTINGS_BPP, CB_RESETCONTENT, 0, 0);
    for (Current = pDeviceEntry->Settings; Current != NULL; Current = Current->Flink)
    {
        TCHAR Buffer[64];
        if (LoadString(hApplet, (2900 + Current->dmBitsPerPel), Buffer, _countof(Buffer)))
        {
            index = (DWORD)SendDlgItemMessage(hwndDlg, IDC_SETTINGS_BPP, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)Buffer);
            if (index == (DWORD)CB_ERR)
            {
                index = (DWORD)SendDlgItemMessage(hwndDlg, IDC_SETTINGS_BPP, CB_ADDSTRING, 0, (LPARAM)Buffer);
                SendDlgItemMessage(hwndDlg, IDC_SETTINGS_BPP, CB_SETITEMDATA, index, Current->dmBitsPerPel);
            }
        }
    }

    /* Fill device description */
    SendDlgItemMessage(hwndDlg, IDC_SETTINGS_DEVICE, WM_SETTEXT, 0, (LPARAM)pDeviceEntry->DeviceDescription);

    /* Fill resolutions slider */
    SendDlgItemMessage(hwndDlg, IDC_SETTINGS_RESOLUTION, TBM_CLEARTICS, TRUE, 0);
    SendDlgItemMessage(hwndDlg, IDC_SETTINGS_RESOLUTION, TBM_SETRANGE, TRUE, MAKELONG(0, pDeviceEntry->ResolutionsCount - 1));

    UpdateDisplay(hwndDlg, pData, TRUE);
}

static VOID
SettingsOnInitDialog(IN HWND hwndDlg)
{
    BITMAP bitmap;
    DWORD Result = 0;
    DWORD iDevNum = 0;
    DWORD i;
    DISPLAY_DEVICE displayDevice;
    PSETTINGS_DATA pData;

    pData = HeapAlloc(GetProcessHeap(), 0, sizeof(SETTINGS_DATA));
    if (pData == NULL)
        return;

    SetWindowLongPtr(hwndDlg, DWLP_USER, (LONG_PTR)pData);

    InitScale(hwndDlg, pData);

    /* Get video cards list */
    pData->DisplayDeviceList = NULL;
    displayDevice.cb = sizeof(displayDevice);
    while (EnumDisplayDevices(NULL, iDevNum, &displayDevice, EDD_GET_DEVICE_INTERFACE_NAME))
    {
        DISPLAY_DEVICE monitor;

        /* Those in use, and those that could be because they have a monitor */
        monitor.cb = sizeof(monitor);
        if ((displayDevice.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) != 0 ||
            (!(displayDevice.StateFlags & DISPLAY_DEVICE_MIRRORING_DRIVER) &&
             EnumDisplayDevices(displayDevice.DeviceName, 0, &monitor, 0)))
        {
            if (AddDisplayDevice(pData, &displayDevice))
                Result++;
        }
        iDevNum++;
    }

    if (Result == 0)
    {
        /* No adapter found */
        EnableWindow(GetDlgItem(hwndDlg, IDC_SETTINGS_BPP), FALSE);
        EnableWindow(GetDlgItem(hwndDlg, IDC_SETTINGS_RESOLUTION), FALSE);
        EnableWindow(GetDlgItem(hwndDlg, IDC_SETTINGS_RESOLUTION_TEXT), FALSE);
        EnableWindow(GetDlgItem(hwndDlg, IDC_SETTINGS_ADVANCED), FALSE);
        ShowWindow(GetDlgItem(hwndDlg, IDC_SETTINGS_SPECTRUM), SW_HIDE);

        /* Do not initialize the color spectrum bitmaps */
        memset(pData->hSpectrumBitmaps, 0, sizeof(pData->hSpectrumBitmaps));
        return;
    }
    else if (Result == 1)
    {
        MONSL_MONINFO monitors;

        /* Single video adapter */
        OnDisplayDeviceChanged(hwndDlg, pData, pData->DisplayDeviceList);

        ShowWindow(GetDlgItem(hwndDlg, IDC_SETTINGS_MONTEXT), SW_HIDE);
        ShowWindow(GetDlgItem(hwndDlg, IDC_SETTINGS_MONSEL), SW_HIDE);

        monitors.Position.x = monitors.Position.y = 0;
        monitors.Size.cx = pData->CurrentDisplayDevice->CurrentSettings->dmPelsWidth;
        monitors.Size.cy = pData->CurrentDisplayDevice->CurrentSettings->dmPelsHeight;
        monitors.Flags = 0;
        SendDlgItemMessage(hwndDlg,
                   IDC_SETTINGS_MONSEL,
                   MSLM_SETMONITORSINFO,
                   1,
                   (LPARAM)&monitors);
    }
    else
    {
        PDISPLAY_DEVICE_ENTRY Primary = pData->DisplayDeviceList;
        DWORD Index = 0;

        ShowWindow(GetDlgItem(hwndDlg, IDC_RESOLUTION_PREVIEW), SW_HIDE);
        MultiMonInit(hwndDlg);

        /* Start with the primary monitor */
        while (Primary->Flink && !Primary->bPrimary)
        {
            Primary = Primary->Flink;
            Index++;
        }
        if (!Primary->bPrimary)
        {
            Primary = pData->DisplayDeviceList;
            Index = 0;
        }
        OnDisplayDeviceChanged(hwndDlg, pData, Primary);
        SendDlgItemMessage(hwndDlg, IDC_SETTINGS_MONSEL, MSLM_SETCURSEL, Index, 0);
    }

    /* Initialize the color spectrum bitmaps */
    for (i = 0; i < NUM_SPECTRUM_BITMAPS; i++)
    {
        pData->hSpectrumBitmaps[i] = LoadImageW(hApplet, MAKEINTRESOURCEW(IDB_SPECTRUM_4 + i), IMAGE_BITMAP, 0, 0, LR_DEFAULTCOLOR);

        if (pData->hSpectrumBitmaps[i] != NULL)
        {
            if (GetObjectW(pData->hSpectrumBitmaps[i], sizeof(BITMAP), &bitmap) != 0)
            {
                pData->cxSource[i] = bitmap.bmWidth;
                pData->cySource[i] = bitmap.bmHeight;
            }
            else
            {
                pData->cxSource[i] = 0;
                pData->cySource[i] = 0;
            }
        }
    }
}

static VOID
ShowResolutionPreview(IN LPDRAWITEMSTRUCT draw, IN PSETTINGS_DATA pData)
{
    HBRUSH hBrush;
    HDC hDC;
    HGDIOBJ hOldObj;
    RECT rcItem = {
        MONITOR_LEFT,
        MONITOR_TOP,
        MONITOR_RIGHT,
        MONITOR_BOTTOM
    };

    hDC = CreateCompatibleDC(draw->hDC);
    hOldObj = SelectObject(hDC, g_GlobalData.hMonitorBitmap);

    /* FIXME: Draw resolution preview bitmap inside monitor. */
    hBrush = CreateSolidBrush(g_GlobalData.desktop_color);
    FillRect(hDC, &rcItem, hBrush);
    DeleteObject(hBrush);

    GdiTransparentBlt(draw->hDC,
                      draw->rcItem.left, draw->rcItem.top,
                      draw->rcItem.right - draw->rcItem.left + 1,
                      draw->rcItem.bottom - draw->rcItem.top + 1,
                      hDC,
                      0, 0,
                      g_GlobalData.bmMonWidth, g_GlobalData.bmMonHeight,
                      MONITOR_ALPHA);

    SelectObject(hDC, hOldObj);
    DeleteDC(hDC);
}

/* Get the ID for SETTINGS_DATA::hSpectrumBitmaps */
static VOID
ShowColorSpectrum(IN HDC hDC, IN LPRECT client, IN DWORD BitsPerPel, IN PSETTINGS_DATA pData)
{
    HDC hdcMem;
    INT iBitmap;

    hdcMem = CreateCompatibleDC(hDC);

    if (!hdcMem)
        return;

    switch(BitsPerPel)
    {
        case 4:  iBitmap = 0; break;
        case 8:  iBitmap = 1; break;
        default: iBitmap = 2;
    }

    if (SelectObject(hdcMem, pData->hSpectrumBitmaps[iBitmap]))
    {
        StretchBlt(hDC,
               client->left, client->top,
               client->right - client->left,
               client->bottom - client->top,
               hdcMem, 0, 0,
               pData->cxSource[iBitmap],
               pData->cySource[iBitmap], SRCCOPY);
    }

    DeleteDC(hdcMem);
}

static VOID
OnBPPChanged(IN HWND hwndDlg, IN PSETTINGS_DATA pData)
{
    /* If new BPP is not compatible with resolution:
     * 1) try to find the nearest smaller matching resolution
     * 2) otherwise, get the nearest bigger resolution
     */
    PSETTINGS_ENTRY Current;
    DWORD dmNewBitsPerPel;
    DWORD index;
    HDC hSpectrumDC;
    HWND hSpectrumControl;
    RECT client;

    index = (DWORD)SendDlgItemMessage(hwndDlg, IDC_SETTINGS_BPP, CB_GETCURSEL, 0, 0);
    dmNewBitsPerPel = (DWORD)SendDlgItemMessage(hwndDlg, IDC_SETTINGS_BPP, CB_GETITEMDATA, index, 0);

    /* Show a new spectrum bitmap */
    hSpectrumControl = GetDlgItem(hwndDlg, IDC_SETTINGS_SPECTRUM);
    hSpectrumDC = GetDC(hSpectrumControl);
    if (hSpectrumDC == NULL)
        return;

    GetClientRect(hSpectrumControl, &client);
    ShowColorSpectrum(hSpectrumDC, &client, dmNewBitsPerPel, pData);
    ReleaseDC(hSpectrumControl, hSpectrumDC);

    /* Find if new parameters are valid */
    Current = pData->CurrentDisplayDevice->CurrentSettings;
    if (dmNewBitsPerPel == Current->dmBitsPerPel)
    {
        /* No change */
        return;
    }

    PropSheet_Changed(GetParent(hwndDlg), hwndDlg);

    if (dmNewBitsPerPel < Current->dmBitsPerPel)
    {
        Current = Current->Blink;
        while (Current != NULL)
        {
            if (Current->dmBitsPerPel == dmNewBitsPerPel
             && Current->dmPelsHeight == pData->CurrentDisplayDevice->CurrentSettings->dmPelsHeight
             && Current->dmPelsWidth == pData->CurrentDisplayDevice->CurrentSettings->dmPelsWidth)
            {
                pData->CurrentDisplayDevice->CurrentSettings = Current;
                UpdateDisplay(hwndDlg, pData, TRUE);
                return;
            }
            Current = Current->Blink;
        }
    }
    else
    {
        Current = Current->Flink;
        while (Current != NULL)
        {
            if (Current->dmBitsPerPel == dmNewBitsPerPel
             && Current->dmPelsHeight == pData->CurrentDisplayDevice->CurrentSettings->dmPelsHeight
             && Current->dmPelsWidth == pData->CurrentDisplayDevice->CurrentSettings->dmPelsWidth)
            {
                pData->CurrentDisplayDevice->CurrentSettings = Current;
                UpdateDisplay(hwndDlg, pData, TRUE);
                return;
            }
            Current = Current->Flink;
        }
    }

    /* Search smaller resolution compatible with current color depth */
    Current = pData->CurrentDisplayDevice->CurrentSettings->Blink;
    while (Current != NULL)
    {
        if (Current->dmBitsPerPel == dmNewBitsPerPel)
        {
            pData->CurrentDisplayDevice->CurrentSettings = Current;
            UpdateDisplay(hwndDlg, pData, TRUE);
            return;
        }
        Current = Current->Blink;
    }

    /* Search bigger resolution compatible with current color depth */
    Current = pData->CurrentDisplayDevice->CurrentSettings->Flink;
    while (Current != NULL)
    {
        if (Current->dmBitsPerPel == dmNewBitsPerPel)
        {
            pData->CurrentDisplayDevice->CurrentSettings = Current;
            UpdateDisplay(hwndDlg, pData, TRUE);
            return;
        }
        Current = Current->Flink;
    }

    /* We shouldn't go there */
}

static VOID
OnResolutionChanged(IN HWND hwndDlg, IN PSETTINGS_DATA pData, IN DWORD NewPosition,
                    IN BOOL bUpdateThumb)
{
    /* If new resolution is not compatible with color depth:
     * 1) try to find the nearest bigger matching color depth
     * 2) otherwise, get the nearest smaller color depth
     */
    PSETTINGS_ENTRY Current;
    DWORD dmNewPelsHeight = pData->CurrentDisplayDevice->Resolutions[NewPosition].dmPelsHeight;
    DWORD dmNewPelsWidth = pData->CurrentDisplayDevice->Resolutions[NewPosition].dmPelsWidth;
    DWORD dmBitsPerPel;
    DWORD dmDisplayFrequency;

    /* Find if new parameters are valid */
    Current = pData->CurrentDisplayDevice->CurrentSettings;
    if (dmNewPelsHeight == Current->dmPelsHeight && dmNewPelsWidth == Current->dmPelsWidth)
    {
        /* No change */
        return;
    }

    PropSheet_Changed(GetParent(hwndDlg), hwndDlg);
    InvalidateRect(GetDlgItem(hwndDlg, IDC_RESOLUTION_PREVIEW), NULL, TRUE);

    dmBitsPerPel = Current->dmBitsPerPel;
    dmDisplayFrequency = Current->dmDisplayFrequency;

    if (CompareSettings(Current, dmNewPelsWidth,
                        dmNewPelsHeight, dmBitsPerPel,
                        dmDisplayFrequency) < 0)
    {
        Current = Current->Blink;
        while (Current != NULL)
        {
            if (Current->dmPelsHeight == dmNewPelsHeight
             && Current->dmPelsWidth  == dmNewPelsWidth
             && Current->dmBitsPerPel == dmBitsPerPel)
            {
                pData->CurrentDisplayDevice->CurrentSettings = Current;
                UpdateDisplay(hwndDlg, pData, bUpdateThumb);
                return;
            }
            Current = Current->Blink;
        }
    }
    else
    {
        Current = Current->Flink;
        while (Current != NULL)
        {
            if (Current->dmPelsHeight == dmNewPelsHeight
             && Current->dmPelsWidth  == dmNewPelsWidth
             && Current->dmBitsPerPel == dmBitsPerPel)
            {
                pData->CurrentDisplayDevice->CurrentSettings = Current;
                UpdateDisplay(hwndDlg, pData, bUpdateThumb);
                return;
            }
            Current = Current->Flink;
        }
    }

    /* Search bigger color depth compatible with current resolution */
    Current = pData->CurrentDisplayDevice->CurrentSettings->Flink;
    while (Current != NULL)
    {
        if (dmNewPelsHeight == Current->dmPelsHeight && dmNewPelsWidth == Current->dmPelsWidth)
        {
            pData->CurrentDisplayDevice->CurrentSettings = Current;
            UpdateDisplay(hwndDlg, pData, bUpdateThumb);
            return;
        }
        Current = Current->Flink;
    }

    /* Search smaller color depth compatible with current resolution */
    Current = pData->CurrentDisplayDevice->CurrentSettings->Blink;
    while (Current != NULL)
    {
        if (dmNewPelsHeight == Current->dmPelsHeight && dmNewPelsWidth == Current->dmPelsWidth)
        {
            pData->CurrentDisplayDevice->CurrentSettings = Current;
            UpdateDisplay(hwndDlg, pData, bUpdateThumb);
            return;
        }
        Current = Current->Blink;
    }

    /* We shouldn't go there */
}

/* Property sheet page callback */
UINT CALLBACK
SettingsPageCallbackProc(HWND hwnd, UINT uMsg, LPPROPSHEETPAGE ppsp)
{
    UINT Ret = 0;

    switch (uMsg)
    {
        case PSPCB_CREATE:
            Ret = RegisterMonitorSelectionControl(hApplet);
            break;

        case PSPCB_RELEASE:
            UnregisterMonitorSelectionControl(hApplet);
            break;
    }

    return Ret;
}

static INT_PTR CALLBACK
ConfirmDlgProc(IN HWND hwndDlg, IN UINT uMsg, IN WPARAM wParam, IN LPARAM lParam)
{
    PTIMEOUTDATA pData;

    pData = (PTIMEOUTDATA)GetWindowLongPtr(hwndDlg, DWLP_USER);

    switch(uMsg)
    {
        case WM_INITDIALOG:
            /* Allocate the local dialog data */
            pData = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(TIMEOUTDATA));
            if (pData == NULL)
                return FALSE;

            /* Link the dialog data to the dialog */
            SetWindowLongPtr(hwndDlg, DWLP_USER, (LONG_PTR)pData);

            /* Timeout in seconds */
            pData->nTimeout = 15;

            /* Load the raw timeout string */
            LoadString(hApplet, IDS_TIMEOUTTEXT, pData->szRawBuffer, _countof(pData->szRawBuffer));

            /* Cook the timeout string and show it */
            _stprintf(pData->szCookedBuffer, pData->szRawBuffer, pData->nTimeout);
            SetDlgItemText(hwndDlg, IDC_TIMEOUTTEXT, pData->szCookedBuffer);

            /* Start the timer (ticks every second)*/
            SetTimer(hwndDlg, 1, 1000, NULL);
            break;

        case WM_TIMER:
            /* Update the timepout value */
            pData->nTimeout--;

            /* Update the timeout text */
            _stprintf(pData->szCookedBuffer, pData->szRawBuffer, pData->nTimeout);
            SetDlgItemText(hwndDlg, IDC_TIMEOUTTEXT, pData->szCookedBuffer);

            /* Kill the timer and return a 'No', if we ran out of time */
            if (pData->nTimeout == 0)
            {
                KillTimer(hwndDlg, 1);
                EndDialog(hwndDlg, IDNO);
            }
            break;

        case WM_COMMAND:
            /* Kill the timer and return the clicked button id */
            KillTimer(hwndDlg, 1);
            EndDialog(hwndDlg, LOWORD(wParam));
            break;

        case WM_DESTROY:
            /* Free the local dialog data */
            HeapFree(GetProcessHeap(), 0, pData);
            break;
    }

    return FALSE;
}

/* FALSE if the user can't see the new picture (or doesn't like it) */
BOOL
ConfirmDisplaySettings(HWND hwndDlg)
{
    return DialogBox(hApplet, MAKEINTRESOURCE(IDD_CONFIRMSETTINGS), hwndDlg, ConfirmDlgProc) == IDYES;
}

BOOL
SwitchDisplayMode(HWND hwndDlg, PWSTR DeviceName, PSETTINGS_ENTRY seInit, PSETTINGS_ENTRY seNew, OUT PLONG rc)
{
    TCHAR Message[1024], Title[256];
    DEVMODE devmode;

    RtlZeroMemory(&devmode, sizeof(devmode));
    devmode.dmSize = (WORD)sizeof(devmode);
    devmode.dmPelsWidth = seNew->dmPelsWidth;
    devmode.dmPelsHeight = seNew->dmPelsHeight;
    devmode.dmBitsPerPel = seNew->dmBitsPerPel;
    devmode.dmDisplayFrequency = seNew->dmDisplayFrequency;
    devmode.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | DM_DISPLAYFREQUENCY;

    *rc = ChangeDisplaySettingsEx(DeviceName,
                                  &devmode,
                                  NULL,
                                  CDS_UPDATEREGISTRY,
                                  NULL);
    switch (*rc)
    {
        case DISP_CHANGE_SUCCESSFUL:
            break;

        case DISP_CHANGE_RESTART:
            LoadString(hApplet, IDS_DISPLAY_SETTINGS, Title, _countof(Title));
            LoadString(hApplet, IDS_APPLY_NEEDS_RESTART, Message, _countof(Message));
            MessageBox(hwndDlg, Message, Title, MB_OK | MB_ICONINFORMATION);
            return FALSE;

        case DISP_CHANGE_FAILED:
        default:
            LoadString(hApplet, IDS_DISPLAY_SETTINGS, Title, _countof(Title));
            LoadString(hApplet, IDS_APPLY_FAILED, Message, _countof(Message));
            MessageBox(hwndDlg, Message, Title, MB_OK | MB_ICONSTOP);
            return FALSE;
    }

    if (ConfirmDisplaySettings(hwndDlg))
    {
        return TRUE;
    }
    else
    {
        devmode.dmPelsWidth = seInit->dmPelsWidth;
        devmode.dmPelsHeight = seInit->dmPelsHeight;
        devmode.dmBitsPerPel = seInit->dmBitsPerPel;
        devmode.dmDisplayFrequency = seInit->dmDisplayFrequency;

        *rc = ChangeDisplaySettingsEx(DeviceName,
                                      &devmode,
                                      NULL,
                                      CDS_UPDATEREGISTRY,
                                      NULL);
        switch (*rc)
        {
            case DISP_CHANGE_SUCCESSFUL:
                return FALSE;

            case DISP_CHANGE_RESTART:
                LoadString(hApplet, IDS_DISPLAY_SETTINGS, Title, _countof(Title));
                LoadString(hApplet, IDS_APPLY_NEEDS_RESTART, Message, _countof(Message));
                MessageBox(hwndDlg, Message, Title, MB_OK | MB_ICONINFORMATION);
                return FALSE;

            case DISP_CHANGE_FAILED:
            default:
                LoadString(hApplet, IDS_DISPLAY_SETTINGS, Title, _countof(Title));
                LoadString(hApplet, IDS_APPLY_FAILED, Message, _countof(Message));
                MessageBox(hwndDlg, Message, Title, MB_OK | MB_ICONSTOP);
                return FALSE;
        }
    }
}

PSETTINGS_ENTRY
FindBestElement(
    _In_ PDISPLAY_DEVICE_ENTRY pDevice)
{
    PSETTINGS_ENTRY Request = &pDevice->InitialSettings, BestEntry = NULL, Current;
    LONG Distance, NearestDistance = MAXLONG;

    /* Find the best entry in the list */
    for (Current = pDevice->Settings; Current; Current = Current->Flink)
    {
        Distance = 0x100000 * labs(Current->dmBitsPerPel       - Request->dmBitsPerPel      ) +
                      0x100 * labs(Current->dmPelsWidth        - Request->dmPelsWidth       ) +
                      0x100 * labs(Current->dmPelsHeight       - Request->dmPelsHeight      ) +
                              labs(Current->dmDisplayFrequency - Request->dmDisplayFrequency);
        if (Distance == 0)
            return Current;

        if (Distance < NearestDistance)
        {
            BestEntry = Current;
            NearestDistance = Distance;
        }
    }

    return BestEntry;
}

static VOID
ApplyDisplaySettings(HWND hwndDlg, PSETTINGS_DATA pData)
{
    BOOL Ret;
    LONG rc;

    Ret = SwitchDisplayMode(hwndDlg,
                            pData->CurrentDisplayDevice->DeviceName,
                            &pData->CurrentDisplayDevice->InitialSettings,
                            pData->CurrentDisplayDevice->CurrentSettings,
                            &rc);

    if (rc != DISP_CHANGE_SUCCESSFUL)
        return;

    if (Ret)
    {
        pData->CurrentDisplayDevice->InitialSettings.dmPelsWidth = pData->CurrentDisplayDevice->CurrentSettings->dmPelsWidth;
        pData->CurrentDisplayDevice->InitialSettings.dmPelsHeight = pData->CurrentDisplayDevice->CurrentSettings->dmPelsHeight;
        pData->CurrentDisplayDevice->InitialSettings.dmBitsPerPel = pData->CurrentDisplayDevice->CurrentSettings->dmBitsPerPel;
        pData->CurrentDisplayDevice->InitialSettings.dmDisplayFrequency = pData->CurrentDisplayDevice->CurrentSettings->dmDisplayFrequency;
    }
    else
    {
        pData->CurrentDisplayDevice->CurrentSettings = FindBestElement(pData->CurrentDisplayDevice);
        UpdateDisplay(hwndDlg, pData, TRUE);
    }
}

/* Property page dialog callback */
INT_PTR CALLBACK
SettingsPageProc(IN HWND hwndDlg, IN UINT uMsg, IN WPARAM wParam, IN LPARAM lParam)
{
    PSETTINGS_DATA pData;

    pData = (PSETTINGS_DATA)GetWindowLongPtr(hwndDlg, DWLP_USER);

    switch(uMsg)
    {
        case WM_INITDIALOG:
        {
            SettingsOnInitDialog(hwndDlg);
            break;
        }
        case WM_DRAWITEM:
        {
            LPDRAWITEMSTRUCT lpDrawItem;
            lpDrawItem = (LPDRAWITEMSTRUCT)lParam;

            switch (lpDrawItem->CtlID)
            {
                case IDC_RESOLUTION_PREVIEW:
                {
                    ShowResolutionPreview(lpDrawItem, pData);
                    break;
                }
                case IDC_SETTINGS_SPECTRUM:
                {
                    ShowColorSpectrum(lpDrawItem->hDC, &lpDrawItem->rcItem, pData->CurrentDisplayDevice->CurrentSettings->dmBitsPerPel, pData);
                    break;
                }
            }
            break;
        }
        case WM_COMMAND:
        {
            DWORD controlId = LOWORD(wParam);
            DWORD command   = HIWORD(wParam);

            if (controlId == IDC_SETTINGS_ADVANCED && command == BN_CLICKED)
            {
                if (DisplayAdvancedSettings(hwndDlg, pData->CurrentDisplayDevice))
                {
                    DEVMODE devmode;
                    ZeroMemory(&devmode, sizeof(devmode));
                    devmode.dmSize = (WORD)sizeof(devmode);
                    if (EnumDisplaySettingsExW(pData->CurrentDisplayDevice->DeviceName,
                                               ENUM_CURRENT_SETTINGS, &devmode, 0))
                    {
                        PSETTINGS_ENTRY pInitialSettings = &pData->CurrentDisplayDevice->InitialSettings;
                        pInitialSettings->dmPelsWidth = devmode.dmPelsWidth;
                        pInitialSettings->dmPelsHeight = devmode.dmPelsHeight;
                        pInitialSettings->dmBitsPerPel = devmode.dmBitsPerPel;
                        pInitialSettings->dmDisplayFrequency = devmode.dmDisplayFrequency;
                        pData->CurrentDisplayDevice->CurrentSettings =
                            FindBestElement(pData->CurrentDisplayDevice);
                        UpdateDisplay(hwndDlg, pData, TRUE);
                    }
                }
            }
            else if (controlId == IDC_SETTINGS_BPP && command == CBN_SELCHANGE)
                OnBPPChanged(hwndDlg, pData);
            else if (command == BN_CLICKED && controlId >= IDC_MULTIMON_PRIMARY && controlId <= IDC_MULTIMON_IDENTIFY)
                MultiMonCommand(hwndDlg, pData->DisplayDeviceList, pData->CurrentDisplayDevice, controlId);
            else if (controlId == IDC_SETTINGS_SCALE && command == CBN_SELCHANGE)
                PropSheet_Changed(GetParent(hwndDlg), hwndDlg);
            break;
        }
        case WM_HSCROLL:
        {
            switch (LOWORD(wParam))
            {
                case TB_LINEUP:
                case TB_LINEDOWN:
                case TB_PAGEUP:
                case TB_PAGEDOWN:
                case TB_TOP:
                case TB_BOTTOM:
                case TB_ENDTRACK:
                {
                    DWORD newPosition = (DWORD)SendDlgItemMessage(hwndDlg, IDC_SETTINGS_RESOLUTION, TBM_GETPOS, 0, 0);
                    OnResolutionChanged(hwndDlg, pData, newPosition, TRUE);
                    break;
                }

                case TB_THUMBTRACK:
                    OnResolutionChanged(hwndDlg, pData, HIWORD(wParam), FALSE);
                    break;
            }
            break;
        }
        case WM_NOTIFY:
        {
            LPNMHDR lpnm = (LPNMHDR)lParam;
            if (lpnm->code == (UINT)PSN_APPLY)
            {
                if (pData->DisplayDeviceList && pData->DisplayDeviceList->Flink)
                {
                    if (MultiMonChanged(pData->DisplayDeviceList))
                    {
                        MultiMonApply(hwndDlg, pData->DisplayDeviceList);
                        UpdateDisplay(hwndDlg, pData, TRUE);
                    }
                }
                else
                if (pData->CurrentDisplayDevice->CurrentSettings->dmPelsWidth != pData->CurrentDisplayDevice->InitialSettings.dmPelsWidth
                 || pData->CurrentDisplayDevice->CurrentSettings->dmPelsHeight != pData->CurrentDisplayDevice->InitialSettings.dmPelsHeight
                 || pData->CurrentDisplayDevice->CurrentSettings->dmBitsPerPel != pData->CurrentDisplayDevice->InitialSettings.dmBitsPerPel)
                {
                    /* Apply new settings */
                    ApplyDisplaySettings(hwndDlg, pData);
                }
                ApplyScale(hwndDlg, pData);
                InitScale(hwndDlg, pData);
            }
            else if (lpnm->code == MSLN_MONITORCHANGED)
            {
                PMONSL_MONNMMONITORCHANGING lpnmi = (PMONSL_MONNMMONITORCHANGING)lParam;
                PDISPLAY_DEVICE_ENTRY Current = pData->DisplayDeviceList;
                ULONG i;
                for (i = 0; i < lpnmi->hdr.Index; i++)
                    Current = Current->Flink;
                OnDisplayDeviceChanged(hwndDlg, pData, Current);
            }
            else if (lpnm->code == MSLN_MONITORMOVED)
            {
                PMONSL_MONNMHDR lpnmm = (PMONSL_MONNMHDR)lParam;
                MultiMonMoved(hwndDlg, pData->DisplayDeviceList, pData->CurrentDisplayDevice,
                              lpnmm->Index, lpnmm->MonitorInfo.Position);
            }
            break;
        }

        case WM_CONTEXTMENU:
        {
            HWND hwndMonSel;
            HMENU hPopup;
            UINT uiCmd;
            POINT pt, ptClient;
            INT Index;

            pt.x = (SHORT)LOWORD(lParam);
            pt.y = (SHORT)HIWORD(lParam);

            hwndMonSel = GetDlgItem(hwndDlg, IDC_SETTINGS_MONSEL);
            if ((HWND)wParam == hwndMonSel)
            {
                if (pt.x == -1 && pt.y == -1)
                {
                    RECT rcMon;

                    Index = (INT)SendMessage(hwndMonSel,
                                             MSLM_GETCURSEL,
                                             0,
                                             0);

                    if (Index >= 0 &&
                        (INT)SendMessage(hwndMonSel,
                                         MSLM_GETMONITORRECT,
                                         Index,
                                         (LPARAM)&rcMon) > 0)
                    {
                        pt.x = rcMon.left + ((rcMon.right - rcMon.left) / 2);
                        pt.y = rcMon.top + ((rcMon.bottom - rcMon.top) / 2);
                    }
                    else
                        pt.x = pt.y = 0;

                    MapWindowPoints(hwndMonSel, NULL, &pt, 1);
                }
                else
                {
                    ptClient = pt;
                    MapWindowPoints(NULL, hwndMonSel, &ptClient, 1);

                    Index = (INT)SendMessage(hwndMonSel,
                                             MSLM_HITTEST,
                                             (WPARAM)&ptClient,
                                             0);
                }

                if (Index >= 0)
                {
                    hPopup = LoadPopupMenu(hApplet,
                                           MAKEINTRESOURCE(IDM_MONITOR_MENU));
                    if (hPopup != NULL)
                    {
                        /* A right click selects the monitor, too */
                        PDISPLAY_DEVICE_ENTRY Current = pData->CurrentDisplayDevice;

                        CheckMenuItem(hPopup, ID_MENU_ATTACHED,
                                      MF_BYCOMMAND | (Current->Mode != DISPLAY_OFF ? MF_CHECKED : MF_UNCHECKED));
                        CheckMenuItem(hPopup, ID_MENU_PRIMARY,
                                      MF_BYCOMMAND | (Current->bPrimary ? MF_CHECKED : MF_UNCHECKED));
                        if (Current->bPrimary)
                        {
                            EnableMenuItem(hPopup, ID_MENU_ATTACHED, MF_BYCOMMAND | MF_GRAYED);
                            EnableMenuItem(hPopup, ID_MENU_PRIMARY, MF_BYCOMMAND | MF_GRAYED);
                        }

                        uiCmd = (UINT)TrackPopupMenu(hPopup,
                                                     TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                                     pt.x,
                                                     pt.y,
                                                     0,
                                                     hwndDlg,
                                                     NULL);

                        switch (uiCmd)
                        {
                            case ID_MENU_ATTACHED:
                            case ID_MENU_PRIMARY:
                            case ID_MENU_IDENTIFY:
                                MultiMonCommand(hwndDlg, pData->DisplayDeviceList,
                                                pData->CurrentDisplayDevice, uiCmd);
                                break;
                            case ID_MENU_PROPERTIES:
                                SendMessage(hwndDlg, WM_COMMAND,
                                            MAKEWPARAM(IDC_SETTINGS_ADVANCED, BN_CLICKED), 0);
                                break;
                        }

                        DestroyMenu(hPopup);
                    }
                }
            }
            break;
        }

        case WM_DESTROY:
        {
            DWORD i;
            PDISPLAY_DEVICE_ENTRY Current = pData->DisplayDeviceList;

            while (Current != NULL)
            {
                PDISPLAY_DEVICE_ENTRY Next = Current->Flink;
                PSETTINGS_ENTRY CurrentSettings = Current->Settings;
                while (CurrentSettings != NULL)
                {
                    PSETTINGS_ENTRY NextSettings = CurrentSettings->Flink;
                    HeapFree(GetProcessHeap(), 0, CurrentSettings);
                    CurrentSettings = NextSettings;
                }
                HeapFree(GetProcessHeap(), 0, Current);
                Current = Next;
            }

            for (i = 0; i < NUM_SPECTRUM_BITMAPS; i++)
            {
                if (pData->hSpectrumBitmaps[i])
                    DeleteObject(pData->hSpectrumBitmaps[i]);
            }

            HeapFree(GetProcessHeap(), 0, pData);
        }
    }
    return FALSE;
}
