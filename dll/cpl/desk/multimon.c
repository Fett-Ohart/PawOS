/*
 * PROJECT:     PawOS Display Control Panel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The part of the Settings page for more than one monitor: which one is the
 *              main one, what the others show, and where they stand
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "desk.h"

#define IDENTIFY_CLASS  L"PawOSMonitorNumber"
#define IDENTIFY_TIME   3000

/* How much room the picture of the monitors gives up for the switches below, in dialog units */
#define ROOM_FOR_SWITCHES   20

static VOID
GetEntryRect(IN PDISPLAY_DEVICE_ENTRY Entry, OUT PRECT prc)
{
    SetRect(prc,
            Entry->Position.x,
            Entry->Position.y,
            Entry->Position.x + Entry->CurrentSettings->dmPelsWidth,
            Entry->Position.y + Entry->CurrentSettings->dmPelsHeight);
}

static PDISPLAY_DEVICE_ENTRY
GetPrimary(IN PDISPLAY_DEVICE_ENTRY List)
{
    PDISPLAY_DEVICE_ENTRY Entry;

    for (Entry = List; Entry != NULL; Entry = Entry->Flink)
    {
        if (Entry->bPrimary)
            return Entry;
    }
    return List;
}

static BOOL
IsFree(IN PDISPLAY_DEVICE_ENTRY List, IN const RECT *prc)
{
    PDISPLAY_DEVICE_ENTRY Entry;
    RECT rc, rcOther;

    for (Entry = List; Entry != NULL; Entry = Entry->Flink)
    {
        if (!Entry->bPlaced)
            continue;
        GetEntryRect(Entry, &rcOther);
        if (IntersectRect(&rc, prc, &rcOther))
            return FALSE;
    }
    return TRUE;
}

/* A place along one side of a monitor: edges and middles that nearly meet, meet */
static LONG
PlaceAlong(IN LONG Pos, IN LONG Size, IN LONG OtherPos, IN LONG OtherSize)
{
    LONG Near = OtherSize / 8;

    Pos = max(min(Pos, OtherPos + OtherSize - Size / 4), OtherPos - Size + Size / 4);
    if (labs(Pos - OtherPos) <= Near)
        return OtherPos;
    if (labs(Pos + Size - OtherPos - OtherSize) <= Near)
        return OtherPos + OtherSize - Size;
    if (labs(Pos + Size / 2 - OtherPos - OtherSize / 2) <= Near)
        return OtherPos + OtherSize / 2 - Size / 2;
    return Pos;
}

/* Finds the nearest place for a monitor where it touches a placed one and covers none */
static VOID
PlaceEntry(IN PDISPLAY_DEVICE_ENTRY List, IN OUT PDISPLAY_DEVICE_ENTRY Entry)
{
    PDISPLAY_DEVICE_ENTRY Other;
    POINT ptBest = Entry->Position;
    LONGLONG llBest = MAXLONGLONG, llDistance, dx, dy;
    LONG cx, cy;
    RECT rc, rcOther;
    INT iSide;

    GetEntryRect(Entry, &rc);
    cx = rc.right - rc.left;
    cy = rc.bottom - rc.top;

    for (Other = List; Other != NULL; Other = Other->Flink)
    {
        if (!Other->bPlaced)
            continue;

        GetEntryRect(Other, &rcOther);
        for (iSide = 0; iSide < 4; iSide++)
        {
            POINT pt;

            if (iSide < 2)
            {
                pt.x = (iSide == 0) ? rcOther.right : rcOther.left - cx;
                pt.y = PlaceAlong(Entry->Position.y, cy, rcOther.top, rcOther.bottom - rcOther.top);
            }
            else
            {
                pt.x = PlaceAlong(Entry->Position.x, cx, rcOther.left, rcOther.right - rcOther.left);
                pt.y = (iSide == 2) ? rcOther.bottom : rcOther.top - cy;
            }

            SetRect(&rc, pt.x, pt.y, pt.x + cx, pt.y + cy);
            if (!IsFree(List, &rc))
                continue;

            dx = pt.x - Entry->Position.x;
            dy = pt.y - Entry->Position.y;
            llDistance = dx * dx + dy * dy;
            if (llDistance < llBest)
            {
                llBest = llDistance;
                ptBest = pt;
            }
        }
    }

    Entry->Position = ptBest;
}

/* Closes gaps, separates monitors that cover each other, and puts the main one at (0,0) */
static VOID
Arrange(IN PDISPLAY_DEVICE_ENTRY List)
{
    PDISPLAY_DEVICE_ENTRY Primary = GetPrimary(List), Entry, Next;
    POINT ptOrigin = Primary->Position;
    LONGLONG llNearest, llDistance;

    for (Entry = List; Entry != NULL; Entry = Entry->Flink)
    {
        Entry->bPlaced = FALSE;
        Entry->Position.x -= ptOrigin.x;
        Entry->Position.y -= ptOrigin.y;
    }

    Primary->Mode = DISPLAY_EXTEND;
    Primary->bPlaced = TRUE;

    /* The nearest ones first, so that a row of three stays a row of three */
    for (;;)
    {
        Next = NULL;
        llNearest = MAXLONGLONG;
        for (Entry = List; Entry != NULL; Entry = Entry->Flink)
        {
            if (Entry->bPlaced || Entry->Mode != DISPLAY_EXTEND)
                continue;
            llDistance = (LONGLONG)Entry->Position.x * Entry->Position.x +
                         (LONGLONG)Entry->Position.y * Entry->Position.y;
            if (llDistance < llNearest)
            {
                llNearest = llDistance;
                Next = Entry;
            }
        }
        if (Next == NULL)
            break;
        PlaceEntry(List, Next);
        Next->bPlaced = TRUE;
    }
}

/* The place to the right of everything */
static LONG
GetRightEnd(IN PDISPLAY_DEVICE_ENTRY List)
{
    PDISPLAY_DEVICE_ENTRY Entry;
    LONG Right = 0;
    RECT rc;

    for (Entry = List; Entry != NULL; Entry = Entry->Flink)
    {
        if (Entry->Mode == DISPLAY_EXTEND)
        {
            GetEntryRect(Entry, &rc);
            Right = max(Right, rc.right);
        }
    }
    return Right;
}

VOID
MultiMonLoad(IN OUT PDISPLAY_DEVICE_ENTRY Entry)
{
    DEVMODE devmode;

    ZeroMemory(&devmode, sizeof(devmode));
    devmode.dmSize = (WORD)sizeof(devmode);
    EnumDisplaySettingsEx(Entry->DeviceName, ENUM_CURRENT_SETTINGS, &devmode, 0);

    Entry->Position.x = devmode.dmPosition.x;
    Entry->Position.y = devmode.dmPosition.y;
    Entry->bPrimary = (Entry->DeviceStateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) != 0;

    if (!(Entry->DeviceStateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP))
        Entry->Mode = DISPLAY_OFF;
    else if (!Entry->bPrimary && Entry->Position.x == 0 && Entry->Position.y == 0)
        Entry->Mode = DISPLAY_SAME;
    else
        Entry->Mode = DISPLAY_EXTEND;

    Entry->InitialPosition = Entry->Position;
    Entry->InitialMode = Entry->Mode;
    Entry->bInitialPrimary = Entry->bPrimary;
}

/* Shows the arrangement in the picture and on the switches */
VOID
MultiMonRefresh(IN HWND hwndDlg, IN PDISPLAY_DEVICE_ENTRY List, IN PDISPLAY_DEVICE_ENTRY Current)
{
    HWND hwndMonSel = GetDlgItem(hwndDlg, IDC_SETTINGS_MONSEL);
    PDISPLAY_DEVICE_ENTRY Entry, Primary;
    PMONSL_MONINFO pMonitors;
    DWORD dwCount = 0, i;
    WCHAR szText[256];
    LONG Right;

    for (Entry = List; Entry != NULL; Entry = Entry->Flink)
        dwCount++;

    Arrange(List);
    Primary = GetPrimary(List);
    Right = GetRightEnd(List);

    pMonitors = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(MONSL_MONINFO) * dwCount);
    if (pMonitors == NULL)
        return;

    for (Entry = List, i = 0; Entry != NULL; Entry = Entry->Flink, i++)
    {
        pMonitors[i].Position = Entry->Position;
        pMonitors[i].Size.cx = Entry->CurrentSettings->dmPelsWidth;
        pMonitors[i].Size.cy = Entry->CurrentSettings->dmPelsHeight;

        if (Entry->Mode == DISPLAY_SAME)
        {
            /* Like a second card, peeking out from behind the main monitor */
            pMonitors[i].Position.x = (LONG)Primary->CurrentSettings->dmPelsWidth / 5 * (LONG)(i + 1);
            pMonitors[i].Position.y = (LONG)Primary->CurrentSettings->dmPelsHeight / 5 * (LONG)(i + 1);
        }
        else if (Entry->Mode == DISPLAY_OFF)
        {
            pMonitors[i].Position.x = Right + Primary->CurrentSettings->dmPelsWidth / 16;
            pMonitors[i].Position.y = 0;
            pMonitors[i].Flags = MSL_MIF_DISABLED;
            Right = pMonitors[i].Position.x + pMonitors[i].Size.cx;
        }

        if (Entry == Current)
        {
            WCHAR szFormat[32];

            LoadStringW(hApplet, IDS_MULTIMON_DEVICE, szFormat, _countof(szFormat));
            StringCchPrintfW(szText, _countof(szText), szFormat, i + 1, Entry->DeviceDescription);
            SetDlgItemTextW(hwndDlg, IDC_SETTINGS_DEVICE, szText);
        }
    }
    SendMessageW(hwndMonSel, MSLM_SETMONITORSINFO, dwCount, (LPARAM)pMonitors);
    HeapFree(GetProcessHeap(), 0, pMonitors);

    CheckDlgButton(hwndDlg, IDC_MULTIMON_PRIMARY, Current->bPrimary ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwndDlg, IDC_MULTIMON_EXTEND, Current->Mode == DISPLAY_EXTEND ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwndDlg, IDC_MULTIMON_SAME, Current->Mode == DISPLAY_SAME ? BST_CHECKED : BST_UNCHECKED);
    EnableWindow(GetDlgItem(hwndDlg, IDC_MULTIMON_PRIMARY), !Current->bPrimary);
    EnableWindow(GetDlgItem(hwndDlg, IDC_MULTIMON_EXTEND), !Current->bPrimary);
    EnableWindow(GetDlgItem(hwndDlg, IDC_MULTIMON_SAME), !Current->bPrimary);
}

static HWND
AddButton(IN HWND hwndDlg, IN INT Id, IN UINT uText, IN DWORD dwStyle, IN INT x, IN INT y, IN INT cx, IN INT cy)
{
    WCHAR szText[128];
    RECT rc;
    HWND hwnd;

    SetRect(&rc, x, y, x + cx, y + cy);
    MapDialogRect(hwndDlg, &rc);
    LoadStringW(hApplet, uText, szText, _countof(szText));
    hwnd = CreateWindowExW(0, WC_BUTTONW, szText, WS_CHILD | WS_VISIBLE | WS_TABSTOP | dwStyle,
                           rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
                           hwndDlg, (HMENU)(ULONG_PTR)Id, hApplet, NULL);
    if (hwnd)
        SendMessageW(hwnd, WM_SETFONT, SendMessageW(hwndDlg, WM_GETFONT, 0, 0), FALSE);
    return hwnd;
}

/* The switches for several monitors. They're made here and not in the dialog, because
 * a PC with one monitor doesn't have them, and because this way every language does. */
VOID
MultiMonInit(IN HWND hwndDlg)
{
    HWND hwndMonSel = GetDlgItem(hwndDlg, IDC_SETTINGS_MONSEL), hwndChild;
    RECT rc, rcRoom;
    INT yMonSel;

    SetRect(&rcRoom, 0, 0, 0, ROOM_FOR_SWITCHES);
    MapDialogRect(hwndDlg, &rcRoom);

    GetWindowRect(hwndMonSel, &rc);
    MapWindowPoints(NULL, hwndDlg, (LPPOINT)&rc, 2);
    yMonSel = rc.bottom;
    SetWindowPos(hwndMonSel, NULL, 0, 0, rc.right - rc.left, rc.bottom - rc.top - rcRoom.bottom,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);

    for (hwndChild = GetWindow(hwndDlg, GW_CHILD); hwndChild; hwndChild = GetWindow(hwndChild, GW_HWNDNEXT))
    {
        GetWindowRect(hwndChild, &rc);
        MapWindowPoints(NULL, hwndDlg, (LPPOINT)&rc, 2);
        if (rc.top >= yMonSel)
        {
            SetWindowPos(hwndChild, NULL, rc.left, rc.top - rcRoom.bottom, 0, 0,
                         SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }

    /* The name of the monitor makes room for the button beside it */
    SetRect(&rcRoom, 0, 0, 160, 9);
    MapDialogRect(hwndDlg, &rcRoom);
    SetWindowPos(GetDlgItem(hwndDlg, IDC_SETTINGS_DEVICE), NULL, 0, 0, rcRoom.right, rcRoom.bottom,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);

    AddButton(hwndDlg, IDC_MULTIMON_PRIMARY, IDS_MULTIMON_PRIMARY, BS_CHECKBOX, 3, 173, 238, 10);
    AddButton(hwndDlg, IDC_MULTIMON_EXTEND, IDS_MULTIMON_EXTEND, BS_CHECKBOX, 3, 184, 238, 10);
    AddButton(hwndDlg, IDC_MULTIMON_SAME, IDS_MULTIMON_SAME, BS_CHECKBOX, 3, 195, 238, 10);
    AddButton(hwndDlg, IDC_MULTIMON_IDENTIFY, IDS_MULTIMON_IDENTIFY, BS_PUSHBUTTON, 170, 87, 70, 15);
}

static VOID
SetMode(IN PDISPLAY_DEVICE_ENTRY List, IN PDISPLAY_DEVICE_ENTRY Current, IN DISPLAY_MODE Mode)
{
    if (Mode == DISPLAY_EXTEND && Current->Mode != DISPLAY_EXTEND)
    {
        Current->Position.x = GetRightEnd(List);
        Current->Position.y = 0;
    }
    Current->Mode = Mode;
}

/* TRUE if something has changed */
BOOL
MultiMonCommand(IN HWND hwndDlg, IN PDISPLAY_DEVICE_ENTRY List, IN PDISPLAY_DEVICE_ENTRY Current, IN UINT uId)
{
    PDISPLAY_DEVICE_ENTRY Entry;

    switch (uId)
    {
        case IDC_MULTIMON_PRIMARY:
        case ID_MENU_PRIMARY:
            if (Current->bPrimary)
                return FALSE;
            SetMode(List, Current, DISPLAY_EXTEND);
            for (Entry = List; Entry != NULL; Entry = Entry->Flink)
                Entry->bPrimary = (Entry == Current);
            break;

        case IDC_MULTIMON_EXTEND:
        case ID_MENU_ATTACHED:
            if (Current->bPrimary)
                return FALSE;
            SetMode(List, Current, Current->Mode == DISPLAY_EXTEND ? DISPLAY_OFF : DISPLAY_EXTEND);
            break;

        case IDC_MULTIMON_SAME:
            if (Current->bPrimary)
                return FALSE;
            SetMode(List, Current, Current->Mode == DISPLAY_SAME ? DISPLAY_OFF : DISPLAY_SAME);
            break;

        case IDC_MULTIMON_IDENTIFY:
        case ID_MENU_IDENTIFY:
            MultiMonIdentify(List);
            return FALSE;

        default:
            return FALSE;
    }

    MultiMonRefresh(hwndDlg, List, Current);
    PropSheet_Changed(GetParent(hwndDlg), hwndDlg);
    return TRUE;
}

/* The user dragged a monitor to another place */
VOID
MultiMonMoved(IN HWND hwndDlg, IN PDISPLAY_DEVICE_ENTRY List, IN PDISPLAY_DEVICE_ENTRY Current, IN INT Index, IN POINT pt)
{
    PDISPLAY_DEVICE_ENTRY Entry = List;

    while (Index-- > 0 && Entry != NULL)
        Entry = Entry->Flink;
    if (Entry == NULL)
        return;

    Entry->Position = pt;
    Entry->Mode = DISPLAY_EXTEND;
    MultiMonRefresh(hwndDlg, List, Current);
    PropSheet_Changed(GetParent(hwndDlg), hwndDlg);
}

BOOL
MultiMonChanged(IN PDISPLAY_DEVICE_ENTRY List)
{
    PDISPLAY_DEVICE_ENTRY Entry;

    for (Entry = List; Entry != NULL; Entry = Entry->Flink)
    {
        if (Entry->Mode != Entry->InitialMode || Entry->bPrimary != Entry->bInitialPrimary)
            return TRUE;
        if (Entry->Mode == DISPLAY_OFF)
            continue;
        if ((Entry->Mode == DISPLAY_EXTEND &&
             (Entry->Position.x != Entry->InitialPosition.x || Entry->Position.y != Entry->InitialPosition.y)) ||
            Entry->CurrentSettings->dmPelsWidth != Entry->InitialSettings.dmPelsWidth ||
            Entry->CurrentSettings->dmPelsHeight != Entry->InitialSettings.dmPelsHeight ||
            Entry->CurrentSettings->dmBitsPerPel != Entry->InitialSettings.dmBitsPerPel)
        {
            return TRUE;
        }
    }
    return FALSE;
}

static LONG
SaveEntry(IN PDISPLAY_DEVICE_ENTRY Entry, IN BOOL bInitial)
{
    PSETTINGS_ENTRY Settings = bInitial ? &Entry->InitialSettings : Entry->CurrentSettings;
    DISPLAY_MODE Mode = bInitial ? Entry->InitialMode : Entry->Mode;
    BOOL bPrimary = bInitial ? Entry->bInitialPrimary : Entry->bPrimary;
    DEVMODE devmode;

    ZeroMemory(&devmode, sizeof(devmode));
    devmode.dmSize = (WORD)sizeof(devmode);
    devmode.dmFields = DM_POSITION | DM_PELSWIDTH | DM_PELSHEIGHT;
    if (Mode != DISPLAY_OFF)
    {
        devmode.dmFields |= DM_BITSPERPEL | DM_DISPLAYFREQUENCY;
        devmode.dmPelsWidth = Settings->dmPelsWidth;
        devmode.dmPelsHeight = Settings->dmPelsHeight;
        devmode.dmBitsPerPel = Settings->dmBitsPerPel;
        devmode.dmDisplayFrequency = Settings->dmDisplayFrequency;
    }
    if (Mode == DISPLAY_EXTEND && !bPrimary)
    {
        devmode.dmPosition.x = bInitial ? Entry->InitialPosition.x : Entry->Position.x;
        devmode.dmPosition.y = bInitial ? Entry->InitialPosition.y : Entry->Position.y;
    }

    return ChangeDisplaySettingsEx(Entry->DeviceName, &devmode, NULL,
                                   CDS_UPDATEREGISTRY | CDS_NORESET | (bPrimary ? CDS_SET_PRIMARY : 0), NULL);
}

static LONG
SetArrangement(IN PDISPLAY_DEVICE_ENTRY List, IN BOOL bInitial)
{
    PDISPLAY_DEVICE_ENTRY Entry;
    LONG rc;
    INT iPass;

    /* The main one first: making it the main one moves the others */
    for (iPass = 0; iPass < 2; iPass++)
    {
        for (Entry = List; Entry != NULL; Entry = Entry->Flink)
        {
            if ((bInitial ? Entry->bInitialPrimary : Entry->bPrimary) != (iPass == 0))
                continue;
            rc = SaveEntry(Entry, bInitial);
            if (rc != DISP_CHANGE_SUCCESSFUL)
                return rc;
        }
    }

    /* And now all of it at once */
    return ChangeDisplaySettingsEx(NULL, NULL, NULL, 0, NULL);
}

/* Applies the whole arrangement and asks if it can be seen. Without an answer everything goes back. */
VOID
MultiMonApply(IN HWND hwndDlg, IN PDISPLAY_DEVICE_ENTRY List)
{
    PDISPLAY_DEVICE_ENTRY Entry;
    WCHAR Message[1024], Title[256];
    LONG rc;

    rc = SetArrangement(List, FALSE);
    if (rc == DISP_CHANGE_SUCCESSFUL)
    {
        if (ConfirmDisplaySettings(hwndDlg))
        {
            for (Entry = List; Entry != NULL; Entry = Entry->Flink)
            {
                Entry->InitialPosition = Entry->Position;
                Entry->InitialMode = Entry->Mode;
                Entry->bInitialPrimary = Entry->bPrimary;
                Entry->InitialSettings.dmPelsWidth = Entry->CurrentSettings->dmPelsWidth;
                Entry->InitialSettings.dmPelsHeight = Entry->CurrentSettings->dmPelsHeight;
                Entry->InitialSettings.dmBitsPerPel = Entry->CurrentSettings->dmBitsPerPel;
                Entry->InitialSettings.dmDisplayFrequency = Entry->CurrentSettings->dmDisplayFrequency;
            }
            return;
        }
    }
    else
    {
        LoadStringW(hApplet, IDS_DISPLAY_SETTINGS, Title, _countof(Title));
        LoadStringW(hApplet, rc == DISP_CHANGE_RESTART ? IDS_APPLY_NEEDS_RESTART : IDS_APPLY_FAILED,
                    Message, _countof(Message));
        MessageBoxW(hwndDlg, Message, Title,
                    MB_OK | (rc == DISP_CHANGE_RESTART ? MB_ICONINFORMATION : MB_ICONSTOP));
        if (rc == DISP_CHANGE_RESTART)
            return;
    }

    SetArrangement(List, TRUE);
    for (Entry = List; Entry != NULL; Entry = Entry->Flink)
    {
        Entry->Position = Entry->InitialPosition;
        Entry->Mode = Entry->InitialMode;
        Entry->bPrimary = Entry->bInitialPrimary;
        Entry->CurrentSettings = FindBestElement(Entry);
    }
}

/* The numbers that show for a moment which monitor is which */
static LRESULT CALLBACK
IdentifyWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_CREATE:
            SetTimer(hwnd, 1, IDENTIFY_TIME, NULL);
            return 0;

        case WM_TIMER:
        case WM_LBUTTONDOWN:
            DestroyWindow(hwnd);
            return 0;

        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            WCHAR szText[32];
            LOGFONTW lf;
            HGDIOBJ hOld;
            RECT rc;

            GetClientRect(hwnd, &rc);
            FillRect(hdc, &rc, GetSysColorBrush(COLOR_HIGHLIGHT));

            GetObjectW(GetStockObject(DEFAULT_GUI_FONT), sizeof(lf), &lf);
            lf.lfHeight = -rc.bottom * 3 / 4;
            lf.lfWidth = 0;
            lf.lfWeight = FW_BOLD;
            lf.lfQuality = ANTIALIASED_QUALITY;
            hOld = SelectObject(hdc, CreateFontIndirectW(&lf));
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, GetSysColor(COLOR_HIGHLIGHTTEXT));
            GetWindowTextW(hwnd, szText, _countof(szText));
            DrawTextW(hdc, szText, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            DeleteObject(SelectObject(hdc, hOld));
            EndPaint(hwnd, &ps);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

VOID
MultiMonIdentify(IN PDISPLAY_DEVICE_ENTRY List)
{
    PDISPLAY_DEVICE_ENTRY Entry, Other;
    WNDCLASSW wc;
    WCHAR szText[32];
    LONG Size;
    INT i, j;

    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = IdentifyWndProc;
    wc.hInstance = hApplet;
    wc.lpszClassName = IDENTIFY_CLASS;
    RegisterClassW(&wc);

    /* It's about what the monitors show now, not about what may be applied later */
    for (Entry = List, i = 1; Entry != NULL; Entry = Entry->Flink, i++)
    {
        if (Entry->InitialMode != DISPLAY_EXTEND)
            continue;

        /* Monitors with the same picture can only show the same numbers */
        StringCchPrintfW(szText, _countof(szText), L"%d", i);
        for (Other = List, j = 1; Entry->bInitialPrimary && Other != NULL; Other = Other->Flink, j++)
        {
            if (Other->InitialMode == DISPLAY_SAME)
                StringCchPrintfW(szText + wcslen(szText), _countof(szText) - wcslen(szText), L"+%d", j);
        }

        Size = min(Entry->InitialSettings.dmPelsWidth, Entry->InitialSettings.dmPelsHeight) / 3;
        ShowWindow(CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, IDENTIFY_CLASS, szText, WS_POPUP,
                                   Entry->InitialPosition.x + Size / 4,
                                   Entry->InitialPosition.y + Entry->InitialSettings.dmPelsHeight - Size - Size / 2,
                                   Size * (LONG)(1 + wcslen(szText)) / 2, Size,
                                   NULL, NULL, hApplet, NULL),
                   SW_SHOWNOACTIVATE);
    }
}
