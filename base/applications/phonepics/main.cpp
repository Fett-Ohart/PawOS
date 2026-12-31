/*
 * PROJECT:     PawOS Phone Photos
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The window: shows what is on the phone and copies it to My Pictures
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * phonepics.exe            opens the window
 * phonepics.exe /arrived   the kit starts it like this when a phone is plugged in; does nothing if it is open already
 */

#include "precomp.h"

#define CLASS_NAME      L"PawPhonePhotos"
#define EDGE            20
#define CELL_CX         (THUMB_CX + 12)
#define CELL_CY         (THUMB_CY + 30)
#define HEADING_CY      34
#define TOP_CY          76
#define BOTTOM_CY       106

static HINSTANCE s_hInstance;
static PAWUI s_Ui;
static HWND s_hwnd, s_hwndNew, s_hwndPicked, s_hwndFolder, s_hwndStop, s_hwndAuto;
static INT s_Scroll, s_Height, s_Hot = -1, s_Last = -1;
static DWORD s_cNew, s_cPicked;
static INT s_Wheel;
static BOOL s_OnlyPicked;

struct CHeading
{
    INT Top;
    WORD Year, Month;
};
static CHeading *s_Headings;
static INT s_cHeadings, s_HeadingRoom;

struct CLock
{
    CLock() { EnterCriticalSection(&g_Phone.Lock); }
    ~CLock() { LeaveCriticalSection(&g_Phone.Lock); }
};

static INT S(INT Size)
{
    return PawUi_Scale(&s_Ui, Size);
}

static LPCWSTR Str(UINT Id, WCHAR (&Buffer)[256])
{
    if (!LoadStringW(s_hInstance, Id, Buffer, _countof(Buffer)))
        Buffer[0] = 0;
    return Buffer;
}

/* The part between the title and the buttons, which scrolls */
static RECT GridRect()
{
    RECT rc;
    GetClientRect(s_hwnd, &rc);
    rc.top = S(TOP_CY);
    rc.bottom = max(rc.top, rc.bottom - S(BOTTOM_CY));
    return rc;
}

static void SetEnabled(HWND hwnd, BOOL Enabled)
{
    if (!IsWindowEnabled(hwnd) == !!Enabled)
    {
        /* Never leave the keyboard on a button that is asleep */
        if (!Enabled && GetFocus() == hwnd)
            SetFocus(s_hwnd);
        EnableWindow(hwnd, Enabled);
    }
}

static void SetTextIfNew(HWND hwnd, LPCWSTR Text)
{
    WCHAR Old[256];
    GetWindowTextW(hwnd, Old, _countof(Old));
    if (lstrcmpW(Old, Text))
    {
        SetWindowTextW(hwnd, Text);
        InvalidateRect(hwnd, NULL, FALSE);
    }
}

static void UpdateButtons()
{
    WCHAR Format[256], Text[256];
    BOOL Ready, Copying;

    {
        CLock Lock;
        Ready = g_Phone.State == PHONE_READY;
        Copying = g_Phone.Copy == COPY_RUNNING;
    }
    Str(s_cNew || !Ready ? IDS_COPY_NEW : IDS_COPY_NEW_NONE, Format);
    StringCchPrintfW(Text, _countof(Text), Format, s_cNew);
    SetTextIfNew(s_hwndNew, Text);
    Str(s_cPicked ? IDS_COPY_PICKED : IDS_COPY_PICKED_NONE, Format);
    StringCchPrintfW(Text, _countof(Text), Format, s_cPicked);
    SetTextIfNew(s_hwndPicked, Text);
    SetEnabled(s_hwndNew, Ready && !Copying && s_cNew);
    SetEnabled(s_hwndPicked, Ready && !Copying && s_cPicked);

    if (!!IsWindowVisible(s_hwndStop) != Copying)
    {
        ShowWindow(s_hwndStop, Copying ? SW_SHOW : SW_HIDE);
        ShowWindow(s_hwndNew, Copying ? SW_HIDE : SW_SHOW);
        ShowWindow(s_hwndPicked, Copying ? SW_HIDE : SW_SHOW);
        EnableWindow(s_hwndStop, Copying);
    }
}

/* Gives every picture its place and tells the other thread which ones can be seen */
static void Arrange()
{
    RECT rc = GridRect();
    INT Left = S(EDGE), Columns = max(1, (rc.right - 2 * Left) / S(CELL_CX));
    INT x = 0, y = 0, View = rc.bottom - rc.top;
    WORD Year = 0xFFFF, Month = 0;
    SCROLLINFO si = { sizeof(si), SIF_ALL | SIF_DISABLENOSCROLL };

    {
        CLock Lock;
        s_cHeadings = 0;
        s_cNew = s_cPicked = 0;
        for (DWORD i = 0; i < g_Phone.Count; i++)
        {
            CPicture *p = g_Phone.Pictures[i];
            s_cNew += p->New;
            s_cPicked += p->Picked;
            if (p->Taken.wYear != Year || p->Taken.wMonth != Month)
            {
                if (x)
                    y += S(CELL_CY);
                x = 0;
                Year = p->Taken.wYear;
                Month = p->Taken.wMonth;
                if (s_cHeadings == s_HeadingRoom)
                {
                    INT Room = s_HeadingRoom ? s_HeadingRoom * 2 : 32;
                    CHeading *New = (CHeading *)realloc(s_Headings, Room * sizeof(*New));
                    if (!New)
                        break;
                    s_Headings = New;
                    s_HeadingRoom = Room;
                }
                s_Headings[s_cHeadings].Top = y;
                s_Headings[s_cHeadings].Year = Year;
                s_Headings[s_cHeadings++].Month = Month;
                y += S(HEADING_CY);
            }
            SetRect(&p->Place, Left + x * S(CELL_CX), y, Left + (x + 1) * S(CELL_CX), y + S(CELL_CY));
            if (++x == Columns)
            {
                x = 0;
                y += S(CELL_CY);
            }
        }
        if (x)
            y += S(CELL_CY);
        s_Height = y;
        s_Scroll = max(0, min(s_Scroll, s_Height - View));

        for (DWORD i = 0; i < g_Phone.Count; i++)
        {
            CPicture *p = g_Phone.Pictures[i];
            p->Wanted = p->Place.bottom > s_Scroll && p->Place.top < s_Scroll + View;
            /* Thousands of small pictures would fill up the memory: far away ones are fetched again when needed */
            if (p->Small && (p->Place.bottom < s_Scroll - 20 * View || p->Place.top > s_Scroll + 21 * View))
            {
                DeleteObject(p->Small);
                p->Small = NULL;
                p->Tried = FALSE;
            }
        }
    }
    si.nMax = max(0, s_Height - 1);
    si.nPage = View;
    si.nPos = s_Scroll;
    SetScrollInfo(s_hwnd, SB_VERT, &si, TRUE);
    UpdateButtons();
}

static void Refresh()
{
    Arrange();
    Phone_Wake();
    InvalidateRect(s_hwnd, NULL, FALSE);
}

static void ScrollTo(INT To)
{
    INT Old = s_Scroll;
    s_Scroll = To;
    Arrange();
    if (s_Scroll != Old)
    {
        s_Hot = -1;
        Phone_Wake();
        InvalidateRect(s_hwnd, NULL, FALSE);
    }
}

static INT HitTest(INT x, INT y)
{
    RECT rc = GridRect();
    POINT pt = { x, y - rc.top + s_Scroll };

    if (y < rc.top || y >= rc.bottom)
        return -1;
    CLock Lock;
    for (DWORD i = 0; i < g_Phone.Count; i++)
        if (PtInRect(&g_Phone.Pictures[i]->Place, pt))
            return i;
    return -1;
}

static void DrawPicture(HDC hdc, HDC hdcSmall, const CPicture *p, INT dy, UINT State)
{
    PCPAWUI Ui = &s_Ui;
    RECT rc = p->Place, rcText;
    WCHAR Text[64], New[256];
    INT cxThumb = g_Phone.ThumbCx, cyThumb = g_Phone.ThumbCy, x, y, cx, cy;

    OffsetRect(&rc, 0, dy);
    InflateRect(&rc, -S(1), -S(1));
    PawUi_Row(Ui, hdc, &rc, State);
    cx = p->Small ? p->cx : cxThumb;
    cy = p->Small ? p->cy : cyThumb;
    x = (rc.left + rc.right - cx) / 2;
    y = rc.top + S(4) + (cyThumb - cy) / 2;
    if (p->Small)
    {
        HGDIOBJ Old = SelectObject(hdcSmall, p->Small);
        BitBlt(hdc, x, y, cx, cy, hdcSmall, 0, 0, SRCCOPY);
        SelectObject(hdcSmall, Old);
    }
    else
    {
        /* The triangle below says enough about a video */
        LPCWSTR Ext = p->Video ? L"" : PathFindExtensionW(p->Name);
        SetRect(&rcText, x, y, x + cx, y + cy);
        PawUi_RoundRect(hdc, &rcText, S(6), 0, 0, 0, Ui->Line, 160);
        lstrcpynW(Text, *Ext ? Ext + 1 : L"", 8);
        CharUpperW(Text);
        PawUi_Text(Ui, hdc, Ui->Small, PawUi_RowText(Ui, State), Text, &rcText,
                   DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    if (p->Video)
    {
        /* A triangle, as on every play button */
        INT mx = x + cx / 2, my = y + cy / 2, r = S(11);
        POINT Points[3] = { { mx - r * 2 / 3, my - r }, { mx - r * 2 / 3, my + r }, { mx + r, my } };
        HGDIOBJ OldBrush = SelectObject(hdc, GetStockObject(WHITE_BRUSH));
        HGDIOBJ OldPen = SelectObject(hdc, GetStockObject(BLACK_PEN));
        Polygon(hdc, Points, 3);
        SelectObject(hdc, OldPen);
        SelectObject(hdc, OldBrush);
    }

    SetRect(&rcText, rc.left + S(5), rc.top + S(4) + cyThumb, rc.right - S(5), rc.bottom);
    Text[0] = 0;
    if (p->Taken.wYear)
        GetDateFormatW(LOCALE_USER_DEFAULT, 0, &p->Taken, L"MMM d", Text, _countof(Text));
    else
        lstrcpynW(Text, p->Name, _countof(Text));
    PawUi_Text(Ui, hdc, Ui->Small, PawUi_RowText(Ui, State), Text, &rcText,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    if (State & PAWUI_CHOSEN)
    {
        /* A tick, so that it isn't only a matter of color */
        HPEN Pen = CreatePen(PS_SOLID, S(2), PawUi_RowText(Ui, State));
        HGDIOBJ Old = SelectObject(hdc, Pen);
        INT tx = rcText.right - S(13), ty = (rcText.top + rcText.bottom) / 2;
        POINT Points[3] = { { tx, ty }, { tx + S(4), ty + S(4) }, { tx + S(12), ty - S(5) } };
        Polyline(hdc, Points, 3);
        SelectObject(hdc, Old);
        DeleteObject(Pen);
    }
    else if (p->New)
        PawUi_Text(Ui, hdc, Ui->Small, Ui->Accent, Str(IDS_NEW, New), &rcText,
                   DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

/* The line under the title, and how full the bar is (-1: no bar) */
static void StatusText(LPWSTR Text, INT Max, INT *Permille, BOOL *Alarm)
{
    WCHAR Format[256], Size[64];
    UINT Id = 0;

    *Permille = -1;
    *Alarm = FALSE;
    Text[0] = 0;
    switch (g_Phone.Copy)
    {
        case COPY_RUNNING:
            StringCchPrintfW(Text, Max, Str(IDS_COPYING, Format), g_Phone.CopyIndex, g_Phone.CopyCount, g_Phone.CopyName);
            *Permille = g_Phone.CopyTotal ? (INT)min(1000, g_Phone.CopyBytes * 1000 / g_Phone.CopyTotal) : 0;
            return;
        case COPY_DONE:
            if (g_Phone.CopyBad)
            {
                *Alarm = TRUE;
                StringCchPrintfW(Text, Max, Str(IDS_FAILED, Format), g_Phone.CopyGood, g_Phone.CopyBad);
            }
            else
                StringCchPrintfW(Text, Max, Str(g_Phone.CopyGood == 1 ? IDS_ONE_COPIED : IDS_DONE, Format), g_Phone.CopyGood);
            return;
        case COPY_STOPPED:
            Id = IDS_STOPPED;
            break;
        case COPY_UNPLUGGED:
            Id = IDS_UNPLUGGED;
            *Alarm = TRUE;
            break;
        case COPY_NO_ROOM:
            *Alarm = TRUE;
            StrFormatByteSizeW(g_Phone.CopyMissing, Size, _countof(Size));
            StringCchPrintfW(Text, Max, Str(IDS_NO_ROOM, Format), Size);
            return;
        case COPY_NO_FOLDER:
            *Alarm = TRUE;
            lstrcpynW(Text, Str(IDS_NO_FOLDER, Format), Max);
            return;
        default:
            break;
    }
    if (Id)
        StringCchPrintfW(Text, Max, Str(Id, Format), g_Phone.CopyGood, g_Phone.CopyCount);
}

static void Paint(HDC hdc, const RECT *Client)
{
    PCPAWUI Ui = &s_Ui;
    RECT rc, rcGrid = GridRect();
    WCHAR Text[512], Format[256], Title[256];
    INT Permille;
    BOOL Alarm;
    HDC hdcSmall = CreateCompatibleDC(hdc);
    HRGN Clip;

    CLock Lock;
    FillRect(hdc, Client, Ui->FaceBrush);

    /* The pictures */
    Clip = CreateRectRgnIndirect(&rcGrid);
    SelectClipRgn(hdc, Clip);
    for (INT i = 0; i < s_cHeadings; i++)
    {
        SYSTEMTIME Month = { s_Headings[i].Year, s_Headings[i].Month, 0, 1 };
        SetRect(&rc, S(EDGE) + S(5), rcGrid.top + s_Headings[i].Top - s_Scroll + S(6), Client->right - S(EDGE), 0);
        rc.bottom = rc.top + S(20);
        if (rc.bottom < rcGrid.top || rc.top > rcGrid.bottom)
            continue;
        if (!Month.wYear || !GetDateFormatW(LOCALE_USER_DEFAULT, 0, &Month, L"MMMM yyyy", Text, _countof(Text)))
            Str(IDS_NO_DATE, *(WCHAR (*)[256])Text);
        PawUi_Heading(Ui, hdc, &rc, Text);
    }
    for (DWORD i = 0; i < g_Phone.Count; i++)
    {
        const CPicture *p = g_Phone.Pictures[i];
        if (p->Place.bottom <= s_Scroll || p->Place.top >= s_Scroll + rcGrid.bottom - rcGrid.top)
            continue;
        DrawPicture(hdc, hdcSmall, p, rcGrid.top - s_Scroll,
                    (p->Picked ? PAWUI_CHOSEN : 0) | ((INT)i == s_Hot ? PAWUI_HOT : 0));
    }
    SelectClipRgn(hdc, NULL);
    DeleteObject(Clip);
    DeleteDC(hdcSmall);

    /* The title and what is going on */
    Str(IDS_NO_PHONE, Title);
    Str(IDS_NO_PHONE_HINT, *(WCHAR (*)[256])Text);
    switch (g_Phone.State)
    {
        case PHONE_NONE:
            break;
        case PHONE_LOCKED:
            Str(IDS_LOCKED, Title);
            Str(IDS_LOCKED_HINT, *(WCHAR (*)[256])Text);
            break;
        case PHONE_BROKEN:
            Str(IDS_BROKEN, Title);
            Str(IDS_BROKEN_HINT, *(WCHAR (*)[256])Text);
            break;
        case PHONE_READING:
        case PHONE_READY:
            if (g_Phone.State == PHONE_READY && !g_Phone.Count)
            {
                Str(IDS_EMPTY, Title);
                Str(IDS_EMPTY_HINT, *(WCHAR (*)[256])Text);
                break;
            }
            if (g_Phone.Name[0])
                lstrcpynW(Title, g_Phone.Name, _countof(Title));
            else
                Str(IDS_PHONE, Title);
            if (g_Phone.State == PHONE_READING)
                StringCchPrintfW(Text, _countof(Text), Str(IDS_READING, Format), g_Phone.Count);
            else
                StringCchPrintfW(Text, _countof(Text), Str(s_cNew ? IDS_COUNT : IDS_COUNT_NONE_NEW, Format), g_Phone.Count, s_cNew);
            break;
    }
    SetRect(&rc, S(EDGE) + S(5), S(10), Client->right - S(EDGE), S(40));
    PawUi_Text(Ui, hdc, Ui->Title, Ui->Text, Title, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    SetRect(&rc, S(EDGE) + S(5), S(40), Client->right - S(EDGE), S(TOP_CY));
    PawUi_Text(Ui, hdc, Ui->Font, Ui->Dim, Text, &rc, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);

    /* The copying, above the buttons */
    StatusText(Text, _countof(Text), &Permille, &Alarm);
    SetRect(&rc, S(EDGE) + S(5), rcGrid.bottom + S(8), Client->right - S(EDGE), rcGrid.bottom + S(28));
    if (Text[0])
        PawUi_Text(Ui, hdc, Alarm ? Ui->Bold : Ui->Font, Alarm ? Ui->Danger : Ui->Text, Text, &rc,
                   DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    if (Permille >= 0)
    {
        SetRect(&rc, S(EDGE) + S(5), rcGrid.bottom + S(32), Client->right - S(EDGE), rcGrid.bottom + S(38));
        PawUi_Bar(Ui, hdc, &rc, Permille, Ui->Accent);
    }
}

static void Place()
{
    RECT rc;
    INT x = S(EDGE) + S(5), y, cy = S(30), Gap = S(8);

    GetClientRect(s_hwnd, &rc);
    y = rc.bottom - S(62);
    MoveWindow(s_hwndNew, x, y, S(130), cy, TRUE);
    MoveWindow(s_hwndStop, x, y, S(130), cy, TRUE);
    MoveWindow(s_hwndPicked, x + S(130) + Gap, y, S(170), cy, TRUE);
    MoveWindow(s_hwndFolder, x + S(300) + 2 * Gap, y, S(140), cy, TRUE);
    MoveWindow(s_hwndAuto, x, rc.bottom - S(26), rc.right - 2 * x, S(20), TRUE);
}

static void LoadLook()
{
    PawUi_Load(&s_Ui, s_hwnd);
    {
        CLock Lock;
        INT cx = S(THUMB_CX), cy = S(THUMB_CY);
        if (g_Phone.ThumbCx && cx != g_Phone.ThumbCx)
        {
            /* Larger letters, larger pictures */
            for (DWORD i = 0; i < g_Phone.Count; i++)
            {
                if (g_Phone.Pictures[i]->Small)
                    DeleteObject(g_Phone.Pictures[i]->Small);
                g_Phone.Pictures[i]->Small = NULL;
                g_Phone.Pictures[i]->Tried = FALSE;
            }
        }
        g_Phone.ThumbCx = cx;
        g_Phone.ThumbCy = cy;
    }
    SendMessageW(s_hwndAuto, WM_SETFONT, (WPARAM)s_Ui.Font, TRUE);
}

static HWND Button(UINT Id, UINT Text, DWORD Style)
{
    WCHAR Buffer[256];
    return CreateWindowW(L"BUTTON", Str(Text, Buffer), WS_CHILD | WS_TABSTOP | Style, 0, 0, 0, 0, s_hwnd,
                         (HMENU)(UINT_PTR)Id, s_hInstance, NULL);
}

static void Toggle(INT Item, BOOL Range)
{
    {
        CLock Lock;
        if (Item < 0 || Item >= (INT)g_Phone.Count || g_Phone.Copy == COPY_RUNNING)
            return;
        BOOL On = !g_Phone.Pictures[Item]->Picked;
        if (Range && s_Last >= 0 && s_Last < (INT)g_Phone.Count)
        {
            for (INT i = min(s_Last, Item); i <= max(s_Last, Item); i++)
                g_Phone.Pictures[i]->Picked = TRUE;
        }
        else
            g_Phone.Pictures[Item]->Picked = On;
        s_Last = Item;
    }
    Refresh();
}

static void PickAll(BOOL On)
{
    {
        CLock Lock;
        for (DWORD i = 0; i < g_Phone.Count; i++)
            g_Phone.Pictures[i]->Picked = On;
    }
    Refresh();
}

static void OpenFolder()
{
    WCHAR Path[MAX_PATH];
    {
        CLock Lock;
        lstrcpynW(Path, g_Phone.Folder, _countof(Path));
    }
    if (GetFileAttributesW(Path) == INVALID_FILE_ATTRIBUTES)
        SHGetFolderPathW(NULL, CSIDL_MYPICTURES | CSIDL_FLAG_CREATE, NULL, 0, Path);
    ShellExecuteW(s_hwnd, L"open", Path, NULL, NULL, SW_SHOWNORMAL);
}

/* On the system from the stick, My Pictures can't be written to. Then the user says where. */
static void AskPlace()
{
    WCHAR Text[256], Path[MAX_PATH];
    BROWSEINFOW Info = { s_hwnd };
    LPITEMIDLIST Pidl;

    Info.lpszTitle = Str(IDS_PICK_PLACE, Text);
    Info.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    Pidl = SHBrowseForFolderW(&Info);
    if (!Pidl)
        return;
    if (SHGetPathFromIDListW(Pidl, Path))
    {
        Phone_SetPlace(Path);
        Phone_Copy(s_OnlyPicked);
    }
    CoTaskMemFree(Pidl);
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    switch (Msg)
    {
        case WM_CREATE:
        {
            DWORD No = 0, cb = sizeof(No);
            DEV_BROADCAST_DEVICEINTERFACE_W Filter = { sizeof(Filter), DBT_DEVTYP_DEVICEINTERFACE };

            s_hwnd = hwnd;
            s_hwndNew = Button(IDC_NEW, IDS_COPY_NEW, WS_VISIBLE | BS_OWNERDRAW);
            s_hwndStop = Button(IDC_STOP, IDS_STOP, BS_OWNERDRAW);
            s_hwndPicked = Button(IDC_PICKED, IDS_COPY_PICKED_NONE, WS_VISIBLE | BS_OWNERDRAW);
            s_hwndFolder = Button(IDC_FOLDER, IDS_FOLDER, WS_VISIBLE | BS_OWNERDRAW);
            s_hwndAuto = Button(IDC_AUTO, IDS_AUTO, WS_VISIBLE | BS_AUTOCHECKBOX);
            SHGetValueW(HKEY_CURRENT_USER, PHONEPICS_KEY, PHONEPICS_NOOPEN, NULL, &No, &cb);
            Button_SetCheck(s_hwndAuto, No ? BST_UNCHECKED : BST_CHECKED);
            Filter.dbcc_classguid = GUID_DEVINTERFACE_PAWOS_PHONE;
            RegisterDeviceNotificationW(hwnd, &Filter, DEVICE_NOTIFY_WINDOW_HANDLE);
            if (!Phone_Start(hwnd))
                return -1;
            LoadLook();
            Place();
            Arrange();
            return 0;
        }

        case WM_THEMECHANGED:
        case WM_SYSCOLORCHANGE:
        case WM_SETTINGCHANGE:
            LoadLook();
            Place();
            Refresh();
            break;

        case WM_SIZE:
            if (wParam != SIZE_MINIMIZED)
            {
                Place();
                Refresh();
            }
            return 0;

        case WM_GETMINMAXINFO:
            if (s_Ui.Dpi)
                ((MINMAXINFO *)lParam)->ptMinTrackSize = { S(520), S(360) };
            return 0;

        case WM_DEVICECHANGE:
            Phone_Wake();
            return TRUE;

        case WM_PHONE_CHANGED:
            Phone_Seen();
            Arrange();
            InvalidateRect(hwnd, NULL, FALSE);
            Phone_Wake();
            return 0;

        case WM_PHONE_READY:
            if (IsIconic(hwnd))
                FlashWindow(hwnd, TRUE);
            return 0;

        case WM_PHONE_NO_FOLDER:
            AskPlace();
            return 0;

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            RECT rc;
            HDC hdc = BeginPaint(hwnd, &ps), hdcMem = CreateCompatibleDC(hdc);
            GetClientRect(hwnd, &rc);
            HBITMAP hBitmap = CreateCompatibleBitmap(hdc, max(1, rc.right), max(1, rc.bottom));
            HGDIOBJ hOld = SelectObject(hdcMem, hBitmap);
            Paint(hdcMem, &rc);
            BitBlt(hdc, 0, 0, rc.right, rc.bottom, hdcMem, 0, 0, SRCCOPY);
            SelectObject(hdcMem, hOld);
            DeleteObject(hBitmap);
            DeleteDC(hdcMem);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_DRAWITEM:
            PawUi_DrawItemButton(&s_Ui, (const DRAWITEMSTRUCT *)lParam, wParam == IDC_NEW ? PAWUI_DO :
                                 wParam == IDC_STOP ? PAWUI_DANGER : PAWUI_PLAIN);
            return TRUE;

        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
            return (LRESULT)PawUi_CtlColor(&s_Ui, (HDC)wParam);

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_NEW:
                case IDC_PICKED:
                    s_OnlyPicked = LOWORD(wParam) == IDC_PICKED;
                    Phone_Copy(s_OnlyPicked);
                    break;
                case IDC_STOP:
                    Phone_Stop();
                    break;
                case IDC_FOLDER:
                    OpenFolder();
                    break;
                case IDC_AUTO:
                {
                    DWORD No = Button_GetCheck(s_hwndAuto) != BST_CHECKED;
                    SHSetValueW(HKEY_CURRENT_USER, PHONEPICS_KEY, PHONEPICS_NOOPEN, REG_DWORD, &No, sizeof(No));
                    break;
                }
            }
            return 0;

        case WM_LBUTTONDOWN:
            SetFocus(hwnd);
            Toggle(HitTest(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)), !!(wParam & MK_SHIFT));
            return 0;

        case WM_MOUSEMOVE:
        case WM_MOUSELEAVE:
        {
            INT Hot = -1;
            if (Msg == WM_MOUSEMOVE)
            {
                TRACKMOUSEEVENT Track = { sizeof(Track), TME_LEAVE, hwnd, 0 };
                TrackMouseEvent(&Track);
                Hot = HitTest(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
            }
            if (Hot != s_Hot)
            {
                s_Hot = Hot;
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        }

        case WM_MOUSEWHEEL:
            s_Wheel += GET_WHEEL_DELTA_WPARAM(wParam);
            if (s_Wheel / 40)
            {
                ScrollTo(s_Scroll - s_Wheel / 40 * S(CELL_CY) / 3);
                s_Wheel %= 40;
            }
            return 0;

        case WM_VSCROLL:
        {
            RECT rc = GridRect();
            SCROLLINFO si = { sizeof(si), SIF_TRACKPOS };
            switch (LOWORD(wParam))
            {
                case SB_LINEUP: ScrollTo(s_Scroll - S(CELL_CY)); break;
                case SB_LINEDOWN: ScrollTo(s_Scroll + S(CELL_CY)); break;
                case SB_PAGEUP: ScrollTo(s_Scroll - (rc.bottom - rc.top)); break;
                case SB_PAGEDOWN: ScrollTo(s_Scroll + (rc.bottom - rc.top)); break;
                case SB_TOP: ScrollTo(0); break;
                case SB_BOTTOM: ScrollTo(s_Height); break;
                case SB_THUMBTRACK:
                case SB_THUMBPOSITION:
                    GetScrollInfo(hwnd, SB_VERT, &si);
                    ScrollTo(si.nTrackPos);
                    break;
            }
            return 0;
        }

        case WM_CLOSE:
        {
            BOOL Copying;
            {
                CLock Lock;
                Copying = g_Phone.Copy == COPY_RUNNING;
            }
            /* Lets the picture that is on its way end cleanly; the .part file goes */
            if (Copying)
            {
                Phone_Stop();
                for (INT i = 0; i < 50 && Copying; i++)
                {
                    Sleep(100);
                    CLock Lock;
                    Copying = g_Phone.Copy == COPY_RUNNING;
                }
            }
            DestroyWindow(hwnd);
            return 0;
        }

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, Msg, wParam, lParam);
}

/* Keys that work wherever the keyboard is, apart from what a button needs */
static BOOL Key(const MSG *Msg)
{
    UINT Code;

    if (Msg->message != WM_KEYDOWN)
        return FALSE;
    switch (Msg->wParam)
    {
        case VK_UP: Code = SB_LINEUP; break;
        case VK_DOWN: Code = SB_LINEDOWN; break;
        case VK_PRIOR: Code = SB_PAGEUP; break;
        case VK_NEXT: Code = SB_PAGEDOWN; break;
        case VK_HOME: Code = SB_TOP; break;
        case VK_END: Code = SB_BOTTOM; break;
        case 'A':
            if (GetKeyState(VK_CONTROL) >= 0)
                return FALSE;
            PickAll(TRUE);
            return TRUE;
        case VK_ESCAPE:
            PickAll(FALSE);
            return TRUE;
        case VK_RETURN:
            /* The main button, unless the keyboard is on another one */
            if (GetFocus() != s_hwnd)
                return FALSE;
            if (IsWindowEnabled(s_hwndNew) && IsWindowVisible(s_hwndNew))
                SendMessageW(s_hwnd, WM_COMMAND, IDC_NEW, 0);
            return TRUE;
        default:
            return FALSE;
    }
    SendMessageW(s_hwnd, WM_VSCROLL, Code, 0);
    return TRUE;
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR CmdLine, int Show)
{
    BOOL Arrived = StrStrIW(CmdLine, L"/arrived") != NULL;
    WCHAR Title[256];
    WNDCLASSEXW Class = { sizeof(Class) };
    RECT Work, rc;
    INT Dpi;
    HDC hdc;
    MSG Msg;

    s_hInstance = hInstance;
    CreateMutexW(NULL, FALSE, L"Local\\PawPhonePhotosRunning");
    if (GetLastError() == ERROR_ALREADY_EXISTS)
    {
        HWND hwnd = NULL;
        for (INT i = 0; !Arrived && !hwnd && i < 30; i++, Sleep(100))
            hwnd = FindWindowW(CLASS_NAME, NULL);
        if (hwnd)
        {
            if (IsIconic(hwnd))
                ShowWindow(hwnd, SW_RESTORE);
            SetForegroundWindow(hwnd);
        }
        return 0;
    }

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    Class.lpfnWndProc = WndProc;
    Class.hInstance = hInstance;
    Class.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    Class.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_PHONEPICS));
    Class.hIconSm = (HICON)LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_PHONEPICS), IMAGE_ICON,
                                      GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    Class.lpszClassName = CLASS_NAME;
    RegisterClassExW(&Class);

    hdc = GetDC(NULL);
    Dpi = GetDeviceCaps(hdc, LOGPIXELSX);
    ReleaseDC(NULL, hdc);
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &Work, 0);
    SetRect(&rc, 0, 0, min(MulDiv(740, Dpi, 96), Work.right - Work.left), min(MulDiv(560, Dpi, 96), Work.bottom - Work.top));
    OffsetRect(&rc, (Work.left + Work.right - rc.right) / 2, (Work.top + Work.bottom - rc.bottom) / 2);
    if (!CreateWindowExW(0, CLASS_NAME, Str(IDS_TITLE, Title), WS_OVERLAPPEDWINDOW | WS_VSCROLL | WS_CLIPCHILDREN,
                         rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, NULL, NULL, hInstance, NULL))
        return 1;
    ShowWindow(s_hwnd, Arrived ? SW_SHOWNORMAL : Show);
    UpdateWindow(s_hwnd);

    while (GetMessageW(&Msg, NULL, 0, 0) > 0)
    {
        if (Key(&Msg) || IsDialogMessageW(s_hwnd, &Msg))
            continue;
        TranslateMessage(&Msg);
        DispatchMessageW(&Msg);
    }
    ExitProcess(0);
}
