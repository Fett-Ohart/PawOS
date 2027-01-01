/*
 * PROJECT:     PawOS Wi-Fi
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The window where one picks a network and types its password
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Talks to the driver directly (sdk/include/reactos/pawwifi.h). Joining known networks by itself, and remembering
 * the passwords, is the driver's job, so nothing here has to run for that.
 */

#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <winioctl.h>
#include <wingdi.h>
#include <winuser.h>
#include <winnls.h>
#include <windowsx.h>
#include <strsafe.h>
#include <reactos/pawui.h>
#include <reactos/pawwifi.h>

#define MOST            64
#define TICK            1
#define DOT             0x2022  /* instead of the letters of a password */
#define ID_PASSWORD     100
#define ID_NAME         101
#define WIDTH           400
#define HEIGHT          560
#define ROW             46
#define LIST_TOP        96
#define LIST_BOTTOM     376

enum { HIT_NONE, HIT_ROW, HIT_JOIN, HIT_LEAVE, HIT_FORGET, HIT_REMEMBER, HIT_SHOW, HIT_REFRESH };

static HINSTANCE g_Instance;
static HWND g_Wnd, g_Password, g_Name;
static PAWUI g_Ui;
static HANDLE g_Card = INVALID_HANDLE_VALUE;
static PAWWIFI_STATE g_State;
static PAWWIFI_NETWORK g_List[MOST];
static INT g_Count, g_Scroll, g_Hit, g_HitRow;
static BOOL g_Remember = TRUE, g_Show, g_Tried;
static DWORD g_LastScan;

/* The chosen row is kept by name, because the order changes all the time */
static BOOL g_Other;                    /* the last row, "Another network" */
static PAWWIFI_NETWORK g_Chosen;        /* Name.Length 0: none */

/* ---- The driver ---- */

static BOOL
Ask(DWORD Code, PVOID In, DWORD InSize, PVOID Out, DWORD OutSize, DWORD *Got)
{
    DWORD Dummy;

    if (g_Card == INVALID_HANDLE_VALUE)
        g_Card = CreateFileW(PAWWIFI_DEVICE, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                             OPEN_EXISTING, 0, NULL);
    if (g_Card == INVALID_HANDLE_VALUE)
        return FALSE;
    if (DeviceIoControl(g_Card, Code, In, InSize, Out, OutSize, Got ? Got : &Dummy, NULL))
        return TRUE;
    if (GetLastError() == ERROR_DEVICE_NOT_CONNECTED || GetLastError() == ERROR_BAD_COMMAND)
    {
        CloseHandle(g_Card); /* the card was taken out */
        g_Card = INVALID_HANDLE_VALUE;
    }
    return FALSE;
}

static BOOL
SameName(const PAWWIFI_NAME *a, const PAWWIFI_NAME *b)
{
    return a->Length == b->Length && !memcmp(a->Name, b->Name, a->Length);
}

static VOID
NameText(const PAWWIFI_NAME *Name, PWSTR Text, INT Size)
{
    INT n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (PCSTR)Name->Name, Name->Length, Text, Size - 1);

    if (!n) /* not UTF-8: an old router */
        n = MultiByteToWideChar(CP_ACP, 0, (PCSTR)Name->Name, Name->Length, Text, Size - 1);
    Text[n] = 0;
}

static BOOL
Busy(VOID)
{
    return g_State.State != PAWWIFI_IDLE && g_State.State != PAWWIFI_ON;
}

static BOOL
IsOn(const PAWWIFI_NETWORK *Net)
{
    return g_State.State == PAWWIFI_ON && SameName(&Net->Name, &g_State.Name);
}

static VOID
Refresh(VOID)
{
    DWORD Got = 0;
    INT i;
    BOOL WasHere = g_State.Size != 0;

    if (!Ask(IOCTL_PAWWIFI_STATE, NULL, 0, &g_State, sizeof(g_State), NULL))
    {
        ZeroMemory(&g_State, sizeof(g_State));
        g_Count = 0;
        return;
    }
    if (!WasHere || (!Busy() && GetTickCount() - g_LastScan > 20000))
    {
        Ask(IOCTL_PAWWIFI_SCAN, NULL, 0, NULL, 0, NULL);
        g_LastScan = GetTickCount();
    }
    if (Ask(IOCTL_PAWWIFI_LIST, NULL, 0, g_List, sizeof(g_List), &Got))
        g_Count = Got / sizeof(g_List[0]);
    for (i = 0; i < g_Count; ++i)
        if (!g_Other && SameName(&g_List[i].Name, &g_Chosen.Name) && g_List[i].Security == g_Chosen.Security)
            g_Chosen = g_List[i];
}

/* ---- Places. Sizes are for 96 dpi ---- */

static RECT
Box(INT Left, INT Top, INT Right, INT Bottom)
{
    RECT rc;

    SetRect(&rc, PawUi_Scale(&g_Ui, Left), PawUi_Scale(&g_Ui, Top), PawUi_Scale(&g_Ui, Right), PawUi_Scale(&g_Ui, Bottom));
    return rc;
}

/* The networks and "Another network" */
static INT
Rows(VOID)
{
    return g_Count + 1;
}

static RECT
RowBox(INT Row)
{
    return Box(12, LIST_TOP + Row * ROW - g_Scroll, WIDTH - 12, LIST_TOP + Row * ROW - g_Scroll + ROW - 2);
}

static INT
MostScroll(VOID)
{
    return max(0, Rows() * ROW - (LIST_BOTTOM - LIST_TOP));
}

static INT
ChosenRow(VOID)
{
    INT i;

    if (g_Other)
        return g_Count;
    for (i = 0; i < g_Count; ++i)
        if (g_Chosen.Name.Length && SameName(&g_List[i].Name, &g_Chosen.Name) && g_List[i].Security == g_Chosen.Security)
            return i;
    return -1;
}

static BOOL
WantsPassword(VOID)
{
    return g_Other || (g_Chosen.Name.Length && g_Chosen.Security == PAWWIFI_WPA2 && !g_Chosen.Known && !IsOn(&g_Chosen));
}

static BOOL
CanJoin(VOID)
{
    INT Length = GetWindowTextLengthW(g_Password);

    if (g_Other)
        return GetWindowTextLengthW(g_Name) && (!Length || Length >= 8);
    if (!g_Chosen.Name.Length || g_Chosen.Security == PAWWIFI_NOT_YET || IsOn(&g_Chosen))
        return FALSE;
    return !WantsPassword() || Length >= 8;
}

/* Is there such a thing right now, and where? */
static BOOL
Place(INT Hit, RECT *rc)
{
    BOOL On = !g_Other && g_Chosen.Name.Length && IsOn(&g_Chosen);
    BOOL Any = g_State.Size && (g_Other || g_Chosen.Name.Length);

    switch (Hit)
    {
        case HIT_REFRESH:
            *rc = Box(WIDTH - 96, 16, WIDTH - 20, 44);
            return g_State.Size != 0;
        case HIT_JOIN:
            *rc = Box(20, HEIGHT - 48, 130, HEIGHT - 18);
            return Any && !On && (g_Other || g_Chosen.Security != PAWWIFI_NOT_YET);
        case HIT_LEAVE:
            *rc = Box(20, HEIGHT - 48, 130, HEIGHT - 18);
            return Any && On;
        case HIT_FORGET:
            *rc = Box(140, HEIGHT - 48, 230, HEIGHT - 18);
            return Any && !g_Other && g_Chosen.Known;
        case HIT_REMEMBER:
            *rc = Box(20, 478, 230, 500);
            return Any && !On && !g_Chosen.Known && (g_Other || g_Chosen.Security != PAWWIFI_NOT_YET);
        case HIT_SHOW:
            *rc = Box(240, 478, WIDTH - 20, 500);
            return Any && WantsPassword();
    }
    return FALSE;
}

static VOID
Arrange(VOID)
{
    BOOL Password = g_State.Size && WantsPassword(), Name = g_State.Size && g_Other;
    RECT rc;

    rc = Box(110, 420, WIDTH - 22, 440);
    MoveWindow(g_Name, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, FALSE);
    rc = Box(110, 450, WIDTH - 22, 470);
    MoveWindow(g_Password, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, FALSE);
    ShowWindow(g_Name, Name ? SW_SHOWNA : SW_HIDE);
    ShowWindow(g_Password, Password ? SW_SHOWNA : SW_HIDE);
    g_Scroll = min(g_Scroll, MostScroll());
    InvalidateRect(g_Wnd, NULL, FALSE);
}

/* ---- Painting ---- */

static INT
Bars(LONG Signal)
{
    return !Signal || Signal >= -55 ? 4 : Signal >= -67 ? 3 : Signal >= -76 ? 2 : 1;
}

static VOID
PaintBars(HDC hdc, INT Left, INT Middle, LONG Signal, COLORREF Color)
{
    INT i, Lit = Bars(Signal);

    for (i = 0; i < 4; ++i)
    {
        RECT rc = Box(Left + i * 6, 0, Left + i * 6 + 4, 0);
        rc.bottom = Middle + PawUi_Scale(&g_Ui, 9);
        rc.top = rc.bottom - PawUi_Scale(&g_Ui, 5 + i * 4);
        PawUi_RoundRect(hdc, &rc, PawUi_Scale(&g_Ui, 1), Color, Color, i < Lit ? 256 : 70, Color, 0);
    }
}

static PCWSTR
Headline(PWSTR Text, INT Size)
{
    WCHAR Name[40];

    NameText(&g_State.Name, Name, ARRAYSIZE(Name));
    switch (g_State.State)
    {
        case PAWWIFI_ON:
            StringCchPrintfW(Text, Size, L"You're on %s.", Name);
            return Text;
        case PAWWIFI_SEARCHING:
            if (!Name[0])
                break;
            StringCchPrintfW(Text, Size, L"Looking for %s...", Name);
            return Text;
        case PAWWIFI_JOINING:
        case PAWWIFI_HANDSHAKE:
            StringCchPrintfW(Text, Size, L"Joining %s...", Name);
            return Text;
    }
    if (g_Tried)
        switch (g_State.Reason)
        {
            case PAWWIFI_NOT_FOUND:
                return L"That network can't be heard from here.";
            case PAWWIFI_WRONG_PASSWORD:
                return L"The password isn't right. Please type it once more.";
            case PAWWIFI_REFUSED:
                return L"The router said no. Sometimes a second try helps.";
            case PAWWIFI_CANT:
                return L"That network uses a protection that PawOS can't do yet.";
        }
    return g_Count ? L"Pick a network." : L"Listening for networks...";
}

static VOID
Paint(HDC hdc, const RECT *Client)
{
    PCPAWUI Ui = &g_Ui;
    WCHAR Text[160], Name[40];
    RECT rc;
    HRGN Clip;
    INT i, Chosen = ChosenRow();

    FillRect(hdc, Client, Ui->FaceBrush);
    rc = Box(20, 12, 300, 46);
    PawUi_Text(Ui, hdc, Ui->Title, Ui->Text, L"Wi-Fi", &rc, 0);
    rc = Box(20, 48, WIDTH - 20, 68);

    if (!g_State.Size)
    {
        rc = Box(20, 56, WIDTH - 20, 190);
        PawUi_Text(Ui, hdc, Ui->Font, Ui->Text,
                   L"PawOS didn't find a Wi-Fi card that it can use yet.\n\nIf this PC has one, its driver is still missing. "
                   L"A network cable works in the meantime.\n\nThis window keeps looking.",
                   &rc, DT_WORDBREAK | DT_NOPREFIX);
        return;
    }
    PawUi_Text(Ui, hdc, Ui->Font, g_Tried && g_State.State == PAWWIFI_IDLE && g_State.Reason ? Ui->Danger : Ui->Dim,
               Headline(Text, ARRAYSIZE(Text)), &rc, 0);
    Place(HIT_REFRESH, &rc);
    PawUi_Button(Ui, hdc, &rc, L"Look again", PAWUI_PLAIN, (g_Hit == HIT_REFRESH ? PAWUI_HOT : 0) |
                 (g_State.Scanning ? PAWUI_DISABLED : 0));
    rc = Box(20, 72, WIDTH - 20, 92);
    PawUi_Heading(Ui, hdc, &rc, L"Networks nearby");

    /* The list */
    rc = Box(0, LIST_TOP, WIDTH, LIST_BOTTOM);
    Clip = CreateRectRgnIndirect(&rc);
    SelectClipRgn(hdc, Clip);
    for (i = 0; i < Rows(); ++i)
    {
        UINT State = (i == Chosen ? PAWUI_CHOSEN : 0) | (g_Hit == HIT_ROW && i == g_HitRow ? PAWUI_HOT : 0);
        COLORREF Color = PawUi_RowText(Ui, State);
        RECT Row = RowBox(i), Line;
        PCWSTR More;

        PawUi_Row(Ui, hdc, &Row, State);
        Line = Row;
        Line.left += PawUi_Scale(Ui, 46);
        Line.right -= PawUi_Scale(Ui, 8);
        if (i == g_Count)
        {
            PawUi_Text(Ui, hdc, Ui->Font, Color, L"Another network, or a hidden one...", &Line, 0);
            break;
        }
        PaintBars(hdc, 22, (Row.top + Row.bottom) / 2, g_List[i].Signal, Color);
        NameText(&g_List[i].Name, Name, ARRAYSIZE(Name));
        Line.bottom = Line.top + PawUi_Scale(Ui, 24);
        Line.top += PawUi_Scale(Ui, 3);
        PawUi_Text(Ui, hdc, Ui->Bold, Color, Name, &Line, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        More = IsOn(&g_List[i]) ? L"Connected" :
               g_List[i].Security == PAWWIFI_NOT_YET ? L"Uses a protection that PawOS can't do yet" :
               g_List[i].Known ? L"Known, joins by itself" :
               g_List[i].Security == PAWWIFI_OPEN ? L"Open: people nearby could listen in" : L"With a password";
        Line.top = Line.bottom - PawUi_Scale(Ui, 1);
        Line.bottom = Row.bottom - PawUi_Scale(Ui, 3);
        PawUi_Text(Ui, hdc, Ui->Small, i == Chosen ? Color : Ui->Dim, More, &Line, 0);
    }
    if (MostScroll())
    {
        INT Room = LIST_BOTTOM - LIST_TOP, All = Rows() * ROW, Top = LIST_TOP + g_Scroll * Room / All;
        rc = Box(WIDTH - 8, Top, WIDTH - 4, Top + Room * Room / All);
        PawUi_RoundRect(hdc, &rc, PawUi_Scale(Ui, 2), Ui->Dim, Ui->Dim, 110, Ui->Dim, 0);
    }
    SelectClipRgn(hdc, NULL);
    DeleteObject(Clip);

    /* The chosen one */
    if (!g_Other && !g_Chosen.Name.Length)
        return;
    NameText(&g_Chosen.Name, Name, ARRAYSIZE(Name));
    rc = Box(20, 388, WIDTH - 20, 408);
    PawUi_Heading(Ui, hdc, &rc, g_Other ? L"Another network" : Name);
    if (g_Other)
    {
        rc = Box(20, 420, 108, 440);
        PawUi_Text(Ui, hdc, Ui->Font, Ui->Text, L"Its name", &rc, 0);
        rc = Box(104, 416, WIDTH - 20, 443);
        PawUi_RoundRect(hdc, &rc, PawUi_Scale(Ui, 6), Ui->Page, Ui->Page, 256, Ui->Line, 256);
    }
    if (WantsPassword())
    {
        rc = Box(20, 450, 108, 470);
        PawUi_Text(Ui, hdc, Ui->Font, Ui->Text, L"Password", &rc, 0);
        rc = Box(104, 446, WIDTH - 20, 473);
        PawUi_RoundRect(hdc, &rc, PawUi_Scale(Ui, 6), Ui->Page, Ui->Page, 256, Ui->Line, 256);
    }
    if (!g_Other)
    {
        Text[0] = 0;
        if (IsOn(&g_Chosen))
        {
            /* No speed here: while nothing is going on, the radio names its slowest one */
            StringCchPrintfW(Text, ARRAYSIZE(Text), L"Signal %ld dBm, channel %lu", g_State.Signal, g_Chosen.Channel);
        }
        else if (g_Chosen.Security == PAWWIFI_NOT_YET)
            StringCchCopyW(Text, ARRAYSIZE(Text), L"PawOS can do WPA2 with a password, and open networks. Many routers have a "
                           L"setting \"WPA2/WPA3\" that works too.");
        else if (g_Chosen.Known)
            StringCchCopyW(Text, ARRAYSIZE(Text), L"The password is remembered.");
        else if (g_Chosen.Security == PAWWIFI_OPEN)
            StringCchCopyW(Text, ARRAYSIZE(Text), L"This network has no password.");
        else
            StringCchCopyW(Text, ARRAYSIZE(Text), L"The password is often on a sticker on the router.");
        rc = Box(20, 412, WIDTH - 20, 446);
        PawUi_Text(Ui, hdc, Ui->Font, Ui->Dim, Text, &rc, DT_WORDBREAK | DT_NOPREFIX);
    }
    for (i = HIT_REMEMBER; i <= HIT_SHOW; ++i)
        if (Place(i, &rc))
        {
            RECT Switch = rc;
            Switch.right = Switch.left + PawUi_Scale(Ui, 36);
            Switch.bottom = Switch.top + PawUi_Scale(Ui, 20);
            PawUi_Switch(Ui, hdc, &Switch, ((i == HIT_SHOW ? g_Show : g_Remember) ? PAWUI_CHOSEN : 0) | (g_Hit == i ? PAWUI_HOT : 0));
            rc.left = Switch.right + PawUi_Scale(Ui, 8);
            PawUi_Text(Ui, hdc, Ui->Font, Ui->Text, i == HIT_SHOW ? L"Show it" : L"Join by itself next time", &rc, 0);
        }
    if (Place(HIT_JOIN, &rc))
        PawUi_Button(Ui, hdc, &rc, L"Connect", PAWUI_DO, (g_Hit == HIT_JOIN ? PAWUI_HOT : 0) | (CanJoin() ? 0 : PAWUI_DISABLED));
    if (Place(HIT_LEAVE, &rc))
        PawUi_Button(Ui, hdc, &rc, L"Disconnect", PAWUI_PLAIN, g_Hit == HIT_LEAVE ? PAWUI_HOT : 0);
    if (Place(HIT_FORGET, &rc))
        PawUi_Button(Ui, hdc, &rc, L"Forget", PAWUI_PLAIN, g_Hit == HIT_FORGET ? PAWUI_HOT : 0);
}

/* ---- Doing ---- */

static VOID
Choose(INT Row)
{
    if (Row < 0 || Row >= Rows())
        return;
    if (Row != ChosenRow())
        SetWindowTextW(g_Password, L"");
    g_Tried = FALSE;
    g_Other = Row == g_Count;
    if (g_Other)
        ZeroMemory(&g_Chosen, sizeof(g_Chosen));
    else
        g_Chosen = g_List[Row];
    if (Row * ROW < g_Scroll)
        g_Scroll = Row * ROW;
    if ((Row + 1) * ROW > g_Scroll + LIST_BOTTOM - LIST_TOP)
        g_Scroll = (Row + 1) * ROW - (LIST_BOTTOM - LIST_TOP);
    Arrange();
    SetFocus(g_Other ? g_Name : WantsPassword() ? g_Password : g_Wnd);
}

static VOID
Join(VOID)
{
    PAWWIFI_JOIN Join;
    WCHAR Text[128];

    if (!CanJoin())
        return;
    ZeroMemory(&Join, sizeof(Join));
    if (g_Other)
    {
        GetWindowTextW(g_Name, Text, ARRAYSIZE(Text));
        Join.Name.Length = WideCharToMultiByte(CP_UTF8, 0, Text, lstrlenW(Text), (PSTR)Join.Name.Name, sizeof(Join.Name.Name), NULL, NULL);
        if (!Join.Name.Length)
        {
            MessageBoxW(g_Wnd, L"A network's name has at most 32 letters.", L"Wi-Fi", MB_ICONINFORMATION);
            return;
        }
    }
    else
        Join.Name = g_Chosen.Name;
    Join.Remember = g_Remember;
    Join.UseKnown = !g_Other && g_Chosen.Known;
    if (WantsPassword())
    {
        GetWindowTextW(g_Password, Text, ARRAYSIZE(Text));
        WideCharToMultiByte(CP_UTF8, 0, Text, -1, Join.Password, sizeof(Join.Password) - 1, NULL, NULL);
    }
    g_Tried = TRUE;
    if (!Ask(IOCTL_PAWWIFI_JOIN, &Join, sizeof(Join), NULL, 0, NULL))
        MessageBoxW(g_Wnd, L"That didn't work. A password has 8 to 63 letters, numbers or signs.", L"Wi-Fi", MB_ICONINFORMATION);
    SecureZeroMemory(&Join, sizeof(Join));
    SecureZeroMemory(Text, sizeof(Text));
    Refresh();
    Arrange();
}

static VOID
Act(INT Hit)
{
    switch (Hit)
    {
        case HIT_REFRESH:
            Ask(IOCTL_PAWWIFI_SCAN, NULL, 0, NULL, 0, NULL);
            g_LastScan = GetTickCount();
            break;
        case HIT_JOIN:
            Join();
            return;
        case HIT_LEAVE:
            Ask(IOCTL_PAWWIFI_LEAVE, NULL, 0, NULL, 0, NULL);
            break;
        case HIT_FORGET:
            Ask(IOCTL_PAWWIFI_FORGET, &g_Chosen.Name, sizeof(g_Chosen.Name), NULL, 0, NULL);
            break;
        case HIT_REMEMBER:
            g_Remember = !g_Remember;
            break;
        case HIT_SHOW:
            g_Show = !g_Show;
            SendMessageW(g_Password, EM_SETPASSWORDCHAR, g_Show ? 0 : DOT, 0);
            InvalidateRect(g_Password, NULL, TRUE);
            break;
        default:
            return;
    }
    Refresh();
    Arrange();
}

static BOOL g_BySign;   /* opened from the sign beside the clock: a click elsewhere closes it */

static VOID
Look(VOID)
{
    PawUi_Load(&g_Ui, g_Wnd);
    SendMessageW(g_Password, WM_SETFONT, (WPARAM)g_Ui.Font, TRUE);
    SendMessageW(g_Name, WM_SETFONT, (WPARAM)g_Ui.Font, TRUE);
}

static LRESULT CALLBACK
WndProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    switch (Msg)
    {
        case WM_CREATE:
            g_Wnd = hWnd;
            g_Name = CreateWindowW(L"EDIT", L"", WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL, 0, 0, 0, 0, hWnd, (HMENU)ID_NAME, g_Instance, NULL);
            g_Password = CreateWindowW(L"EDIT", L"", WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD, 0, 0, 0, 0, hWnd,
                                       (HMENU)ID_PASSWORD, g_Instance, NULL);
            SendMessageW(g_Password, EM_SETPASSWORDCHAR, DOT, 0);
            SendMessageW(g_Password, EM_LIMITTEXT, 63, 0);
            SendMessageW(g_Name, EM_LIMITTEXT, 32, 0);
            Look();
            Refresh();
            Arrange();
            SetTimer(hWnd, TICK, 1000, NULL);
            return 0;

        case WM_THEMECHANGED:
        case WM_SYSCOLORCHANGE:
        case WM_SETTINGCHANGE:
            Look();
            Arrange();
            break;

        case WM_TIMER:
        {
            BOOL WasOn = g_State.State == PAWWIFI_ON;
            Refresh();
            if (g_State.State == PAWWIFI_ON && !WasOn)
            {
                /* Show the one we're on, whichever way it came about */
                INT i;
                for (i = 0; i < g_Count; ++i)
                    if (IsOn(&g_List[i]) && (g_Tried || !g_Chosen.Name.Length))
                        Choose(i);
                SetWindowTextW(g_Password, L"");
                g_Tried = FALSE;
            }
            Arrange();
            return 0;
        }

        case WM_ACTIVATE:
        {
            DWORD Other = 0;

            if (LOWORD(wParam) != WA_INACTIVE || !g_BySign)
                break;
            if (lParam)
                GetWindowThreadProcessId((HWND)lParam, &Other);
            if (Other != GetCurrentProcessId())
            {
                /* Something else was clicked. The driver goes on by itself if it was just joining */
                SetPropW(FindWindowW(L"Shell_TrayWnd", NULL), PAWWIFI_CLOSED_AT, ULongToHandle(GetTickCount() | 1));
                g_BySign = FALSE;
                PostMessageW(hWnd, WM_CLOSE, 0, 0);
            }
            return 0;
        }

        case WM_ERASEBKGND:
            return 1;

        case WM_CTLCOLOREDIT:
            SetTextColor((HDC)wParam, g_Ui.Text);
            SetBkColor((HDC)wParam, g_Ui.Page);
            return (LRESULT)g_Ui.PageBrush;

        case WM_COMMAND:
            if (HIWORD(wParam) == EN_CHANGE)
                InvalidateRect(hWnd, NULL, FALSE);
            return 0;

        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            RECT rc;
            HDC hdc = BeginPaint(hWnd, &ps), hdcMem;
            HBITMAP hBitmap;
            HGDIOBJ hOld;

            GetClientRect(hWnd, &rc);
            hdcMem = CreateCompatibleDC(hdc);
            hBitmap = CreateCompatibleBitmap(hdc, max(1, rc.right), max(1, rc.bottom));
            hOld = SelectObject(hdcMem, hBitmap);
            Paint(hdcMem, &rc);
            BitBlt(hdc, 0, 0, rc.right, rc.bottom, hdcMem, 0, 0, SRCCOPY);
            SelectObject(hdcMem, hOld);
            DeleteObject(hBitmap);
            DeleteDC(hdcMem);
            EndPaint(hWnd, &ps);
            return 0;
        }

        case WM_MOUSEMOVE:
        case WM_MOUSELEAVE:
        {
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            INT i, Hit = HIT_NONE, Row = -1;
            RECT rc;

            if (Msg == WM_MOUSEMOVE)
            {
                TRACKMOUSEEVENT Track = { sizeof(Track), TME_LEAVE, hWnd, 0 };
                TrackMouseEvent(&Track);
                for (i = HIT_JOIN; i <= HIT_REFRESH; ++i)
                    if (Place(i, &rc) && PtInRect(&rc, pt))
                        Hit = i;
                rc = Box(0, LIST_TOP, WIDTH, LIST_BOTTOM);
                if (g_State.Size && PtInRect(&rc, pt))
                    for (i = 0; i < Rows(); ++i)
                    {
                        rc = RowBox(i);
                        if (PtInRect(&rc, pt))
                        {
                            Hit = HIT_ROW;
                            Row = i;
                        }
                    }
            }
            if (Hit != g_Hit || Row != g_HitRow)
            {
                g_Hit = Hit;
                g_HitRow = Row;
                InvalidateRect(hWnd, NULL, FALSE);
            }
            return 0;
        }

        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
            WndProc(hWnd, WM_MOUSEMOVE, wParam, lParam);
            if (g_Hit == HIT_ROW)
            {
                Choose(g_HitRow);
                if (Msg == WM_LBUTTONDBLCLK)
                    Join();
            }
            else
                Act(g_Hit);
            return 0;

        case WM_MOUSEWHEEL:
            g_Scroll = max(0, min(MostScroll(), g_Scroll - GET_WHEEL_DELTA_WPARAM(wParam) * ROW / WHEEL_DELTA));
            InvalidateRect(hWnd, NULL, FALSE);
            return 0;

        case WM_DESTROY:
            PawUi_Free(&g_Ui);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

/* The keys work wherever the cursor is. TRUE: done with it */
static BOOL
Key(const MSG *Msg)
{
    if (Msg->message == WM_CHAR && (Msg->wParam == '\r' || Msg->wParam == '\t' || Msg->wParam == 27))
        return TRUE; /* fields would beep */
    if (Msg->message != WM_KEYDOWN)
        return FALSE;
    switch (Msg->wParam)
    {
        case VK_ESCAPE:
            DestroyWindow(g_Wnd);
            return TRUE;
        case VK_RETURN:
            if (!g_Other && g_Chosen.Name.Length && IsOn(&g_Chosen))
                return TRUE;
            Join();
            return TRUE;
        case VK_F5:
            Act(HIT_REFRESH);
            return TRUE;
        case VK_UP:
        case VK_DOWN:
            if (ChosenRow() < 0)
                Choose(0);
            else
                Choose(ChosenRow() + (Msg->wParam == VK_DOWN ? 1 : -1));
            return TRUE;
        case VK_TAB:
            SetFocus(GetFocus() == g_Name && IsWindowVisible(g_Password) ? g_Password :
                     GetFocus() == g_Password && IsWindowVisible(g_Name) ? g_Name :
                     IsWindowVisible(g_Password) ? g_Password : g_Wnd);
            return TRUE;
    }
    return FALSE;
}

int WINAPI
wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPWSTR lpCmdLine, int nCmdShow)
{
    static const WCHAR ClassName[] = L"PawWifiWindow";
    WNDCLASSW Class = { 0 };
    PAWUI Ui = { 0 };
    DWORD Style = WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    RECT rc, Work;
    HWND hWnd;
    MSG Msg;

    /* One window is enough, also after a double click on the icon */
    CreateMutexW(NULL, FALSE, L"PawWifiWindow");
    if (GetLastError() == ERROR_ALREADY_EXISTS)
    {
        DWORD Try;

        for (Try = 0; !(hWnd = FindWindowW(ClassName, NULL)) && Try < 20; Try++)
            Sleep(100);
        if (!hWnd)
            return 0;
        ShowWindow(hWnd, SW_RESTORE);
        SetForegroundWindow(hWnd);
        return 0;
    }
    g_Instance = hInstance;
    g_BySign = wcsstr(lpCmdLine, PAWWIFI_BY_SIGN) != NULL;
    if (g_BySign)
        Style &= ~WS_MINIMIZEBOX;
    Class.style = CS_DBLCLKS;
    Class.lpfnWndProc = WndProc;
    Class.hInstance = hInstance;
    Class.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    Class.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(1));
    Class.lpszClassName = ClassName;
    RegisterClassW(&Class);

    /* Beside the clock, where the icon is */
    PawUi_Load(&Ui, NULL);
    SetRect(&rc, 0, 0, PawUi_Scale(&Ui, WIDTH), PawUi_Scale(&Ui, HEIGHT));
    PawUi_Free(&Ui);
    AdjustWindowRect(&rc, Style, FALSE);
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &Work, 0);
    hWnd = CreateWindowW(ClassName, L"Wi-Fi", Style, max(Work.left, Work.right - (rc.right - rc.left) - 12),
                         max(Work.top, Work.bottom - (rc.bottom - rc.top) - 12), rc.right - rc.left, rc.bottom - rc.top,
                         NULL, NULL, hInstance, NULL);
    if (!hWnd)
        return 1;
    ShowWindow(hWnd, nCmdShow);
    SetForegroundWindow(hWnd);

    while (GetMessageW(&Msg, NULL, 0, 0) > 0)
    {
        if (Key(&Msg))
            continue;
        TranslateMessage(&Msg);
        DispatchMessageW(&Msg);
    }
    return 0;
}
