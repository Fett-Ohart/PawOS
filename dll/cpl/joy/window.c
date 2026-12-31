/*
 * PROJECT:     PawOS Game Controllers
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The window: which controllers there are, and whether every button works
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Shows a controller the way games see it. Most ask XInput, which knows up to four; those get buttons with names and a
 * rumble test. All others come from DirectInput, with numbers.
 */

#include "joy.h"
#include <winreg.h>
#include <wingdi.h>
#include <winuser.h>
#include <windowsx.h>
#include <dbt.h>
#include <shellapi.h>
#define DIRECTINPUT_VERSION 0x0800
#include <dinput.h>
#include <xinput.h>
#include <reactos/pawui.h>

#define WINDOW_CLASS    L"PawControllers"
#define WIDTH           660
#define HEIGHT          470
#define WINDOW_STYLE    (WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX)
#define LEFT            220     /* where the page beside the list begins */
#define RIGHT           (WIDTH - 20)
#define MAX_PADS        8

#define TIMER_POLL      1
#define TIMER_LOOK      2
#define TIMER_CALM      3

#define SETTINGS_KEY    L"Software\\PawOS\\Controllers"
#define SETTINGS_VALUE  L"PlayStationAsXbox"

enum { ITEM_PAD = 0, ITEM_SHAKE = MAX_PADS, ITEM_SWITCH, ITEM_BLUETOOTH, ITEM_COUNT };

typedef struct
{
    XINPUT_CAPABILITIES Capabilities;
    WORD VendorId, ProductId, VersionNumber, unk1;
    DWORD unk2;
} CAPABILITIES_EX;
typedef DWORD (WINAPI *GET_CAPABILITIES_EX)(DWORD, DWORD, DWORD, CAPABILITIES_EX *);

typedef struct
{
    WCHAR Name[128];
    INT Player;                     /* what XInput calls it, or -1 */
    UINT PlayStation;   /* 4 or 5, 0 for everything else */
    BOOL Wireless;
    GUID Instance;                  /* DirectInput's name for it, all zero if it only has a player number */
    IDirectInputDevice8W *Device;   /* open only without a player number */
    DWORD Buttons, Axes;
} PAD;

typedef struct
{
    BOOL There;
    XINPUT_GAMEPAD x;
    DIJOYSTATE d;
} STATE;

static struct
{
    HWND hWnd;
    PAWUI Ui;
    IDirectInput8W *Input;
    GET_CAPABILITIES_EX GetCapabilitiesEx;
    PAD Pads[MAX_PADS];
    INT Count, Chosen, Hot;
    DWORD Players;                  /* one bit for each that XInput had at the last look */
    STATE State;
    BOOL AsXbox, SwitchFailed, HaveBluetooth, Focus;
} g;

/* ---- Which controllers there are ---- */

static DWORD
CountPlayers(void)
{
    XINPUT_STATE State;
    DWORD i, Players = 0;

    for (i = 0; i < XUSER_MAX_COUNT; i++)
        if (XInputGetState(i, &State) == ERROR_SUCCESS)
            Players |= 1 << i;
    return Players;
}

static void
CloseDevices(PAD *Pads, INT Count)
{
    INT i;

    for (i = 0; i < Count; i++)
    {
        if (!Pads[i].Device)
            continue;
        IDirectInputDevice8_Unacquire(Pads[i].Device);
        IDirectInputDevice8_Release(Pads[i].Device);
        Pads[i].Device = NULL;
    }
}

typedef struct { PAD Pads[MAX_PADS]; WORD Vendor[MAX_PADS], Product[MAX_PADS]; INT Count; } FOUND;

static BOOL CALLBACK
FoundOne(const DIDEVICEINSTANCEW *Instance, void *Context)
{
    FOUND *Found = Context;
    PAD *Pad = &Found->Pads[Found->Count];

    if (Found->Count == MAX_PADS)
        return DIENUM_STOP;
    ZeroMemory(Pad, sizeof(*Pad));
    lstrcpynW(Pad->Name, Instance->tszProductName, _countof(Pad->Name));
    Pad->Player = -1;
    Pad->Instance = Instance->guidInstance;
    /* the first half of this GUID is product and vendor number */
    Found->Vendor[Found->Count] = LOWORD(Instance->guidProduct.Data1);
    Found->Product[Found->Count] = HIWORD(Instance->guidProduct.Data1);
    Found->Count++;
    return DIENUM_CONTINUE;
}

static void
Open(PAD *Pad)
{
    DIDEVCAPS Caps = { sizeof(Caps) };
    DIPROPRANGE Range = { { sizeof(Range), sizeof(DIPROPHEADER), 0, DIPH_DEVICE }, -1000, 1000 };

    if (FAILED(IDirectInput8_CreateDevice(g.Input, &Pad->Instance, &Pad->Device, NULL)))
    {
        Pad->Device = NULL;
        return;
    }
    IDirectInputDevice8_SetDataFormat(Pad->Device, &c_dfDIJoystick);
    IDirectInputDevice8_SetCooperativeLevel(Pad->Device, g.hWnd, DISCL_BACKGROUND | DISCL_NONEXCLUSIVE);
    IDirectInputDevice8_SetProperty(Pad->Device, DIPROP_RANGE, &Range.diph);
    if (SUCCEEDED(IDirectInputDevice8_GetCapabilities(Pad->Device, &Caps)))
    {
        Pad->Buttons = min(Caps.dwButtons, 32);
        Pad->Axes = Caps.dwAxes;
    }
    IDirectInputDevice8_Acquire(Pad->Device);
}

static void
Look(void)
{
    CAPABILITIES_EX Caps;
    FOUND Found = { 0 };
    PAD Old = { L"" }, Move;
    DWORD Players = CountPlayers();
    INT i, k, Chosen = 0;

    if (g.Count)
        Old = g.Pads[g.Chosen];
    if (g.Input)
        IDirectInput8_EnumDevices(g.Input, DI8DEVCLASS_GAMECTRL, FoundOne, &Found, DIEDFL_ATTACHEDONLY);

    /* Bring the two views together. Two of the same model are taken in the order in which they come */
    for (i = 0; i < XUSER_MAX_COUNT; i++)
    {
        if (!(Players & (1 << i)))
            continue;
        ZeroMemory(&Caps, sizeof(Caps));
        if (g.GetCapabilitiesEx)
            g.GetCapabilitiesEx(1, i, 0, &Caps);
        for (k = 0; k < Found.Count; k++)
            if (Found.Pads[k].Player < 0 && Found.Vendor[k] == Caps.VendorId && Found.Product[k] == Caps.ProductId)
                break;
        if (k == Found.Count)
        {
            if (k == MAX_PADS)
                continue;
            ZeroMemory(&Found.Pads[k], sizeof(PAD));
            lstrcpynW(Found.Pads[k].Name, L"Controller", _countof(Found.Pads[k].Name));
            Found.Count++;
        }
        Found.Pads[k].Player = i;
        Found.Pads[k].PlayStation = Caps.VendorId != 0x054C ? 0 :
                                     Caps.ProductId == 0x0CE6 || Caps.ProductId == 0x0DF2 ? 5 : 4;
        /* both only call themselves "wireless controller" */
        if (Found.Pads[k].PlayStation)
        {
            lstrcpynW(Found.Pads[k].Name, Found.Pads[k].PlayStation == 5 ?
                      L"PlayStation 5 Controller" : L"PlayStation 4 Controller", _countof(Found.Pads[k].Name));
        }
        Found.Pads[k].Wireless = (Caps.Capabilities.Flags & 0x0002) != 0;
    }

    /* Players first, in their order */
    for (i = 1; i < Found.Count; i++)
    {
        Move = Found.Pads[i];
        for (k = i; k > 0 && (UINT)Found.Pads[k - 1].Player > (UINT)Move.Player; k--)
            Found.Pads[k] = Found.Pads[k - 1];
        Found.Pads[k] = Move;
    }

    CloseDevices(g.Pads, g.Count);
    CopyMemory(g.Pads, Found.Pads, sizeof(g.Pads));
    g.Count = Found.Count;
    g.Players = Players;
    for (i = 0; i < g.Count; i++)
    {
        if (g.Pads[i].Player < 0)
            Open(&g.Pads[i]);
        if (g.Pads[i].Player == Old.Player && IsEqualGUID(&g.Pads[i].Instance, &Old.Instance))
            Chosen = i;
    }
    g.Chosen = Chosen;
    g.Hot = -1;
    ZeroMemory(&g.State, sizeof(g.State));
    InvalidateRect(g.hWnd, NULL, FALSE);
}

/* TRUE if something moved */
static BOOL
Read(void)
{
    PAD *Pad = &g.Pads[g.Chosen];
    XINPUT_STATE State;
    STATE New;

    ZeroMemory(&New, sizeof(New));
    if (!g.Count)
        return FALSE;
    if (Pad->Player >= 0)
    {
        New.There = XInputGetState(Pad->Player, &State) == ERROR_SUCCESS;
        if (New.There)
            New.x = State.Gamepad;
    }
    else if (Pad->Device)
    {
        IDirectInputDevice8_Poll(Pad->Device);
        New.There = SUCCEEDED(IDirectInputDevice8_GetDeviceState(Pad->Device, sizeof(New.d), &New.d));
        if (!New.There)
        {
            ZeroMemory(&New.d, sizeof(New.d));
            IDirectInputDevice8_Acquire(Pad->Device);
        }
    }
    if (!memcmp(&New, &g.State, sizeof(New)))
        return FALSE;
    g.State = New;
    return TRUE;
}

static void
Shake(BOOL On)
{
    XINPUT_VIBRATION Speed = { On ? 0xC000 : 0, On ? 0xC000 : 0 };
    INT i;

    if (On && g.Count && g.Pads[g.Chosen].Player >= 0)
    {
        XInputSetState(g.Pads[g.Chosen].Player, &Speed);
        SetTimer(g.hWnd, TIMER_CALM, 800, NULL);
    }
    else if (!On)
    {
        KillTimer(g.hWnd, TIMER_CALM);
        for (i = 0; i < XUSER_MAX_COUNT; i++)
            XInputSetState(i, &Speed);
    }
}

/* ---- The switch for PlayStation controllers ---- */

static void
ReadSwitch(void)
{
    DWORD Value = 1, Size = sizeof(Value);
    HKEY hKey;

    g.AsXbox = TRUE;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, SETTINGS_KEY, 0, KEY_READ, &hKey))
        return;
    if (!RegQueryValueExW(hKey, SETTINGS_VALUE, NULL, NULL, (BYTE *)&Value, &Size))
        g.AsXbox = Value != 0;
    RegCloseKey(hKey);
}

static void
ToggleSwitch(void)
{
    DWORD Value = !g.AsXbox;
    LONG Error;
    HKEY hKey;

    Error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, SETTINGS_KEY, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL);
    if (!Error)
    {
        Error = RegSetValueExW(hKey, SETTINGS_VALUE, 0, REG_DWORD, (const BYTE *)&Value, sizeof(Value));
        RegCloseKey(hKey);
    }
    g.SwitchFailed = Error != ERROR_SUCCESS;
    ReadSwitch();
    InvalidateRect(g.hWnd, NULL, FALSE);
}

/* ---- Drawing ---- */

static RECT
Box(INT Left, INT Top, INT Right, INT Bottom)
{
    RECT rc;

    SetRect(&rc, PawUi_Scale(&g.Ui, Left), PawUi_Scale(&g.Ui, Top), PawUi_Scale(&g.Ui, Right), PawUi_Scale(&g.Ui, Bottom));
    return rc;
}

/* Every clickable thing has one place. Empty: not there right now */
static RECT
Place(INT Item)
{
    static const RECT Nowhere = { 0 };

    if (Item < MAX_PADS)
        return Item < g.Count ? Box(8, 10 + Item * 36, 198, 42 + Item * 36) : Nowhere;
    if (Item == ITEM_SHAKE && g.Count && g.Pads[g.Chosen].Player >= 0)
        return Box(LEFT, 304, LEFT + 120, 334);
    if (Item == ITEM_SWITCH)
        return Box(RIGHT - 36, 392, RIGHT, 412);
    if (Item == ITEM_BLUETOOTH && !g.Count && g.HaveBluetooth)
        return Box(LEFT, 110, LEFT + 190, 140);
    return Nowhere;
}

static UINT
ItemState(INT Item)
{
    return g.Hot == Item ? PAWUI_HOT : 0;
}

/* A button's name, with an outline. Filled while it is held down */
static void
Chip(HDC hdc, INT Left, INT Top, INT Width, PCWSTR Name, BOOL Down)
{
    PCPAWUI Ui = &g.Ui;
    RECT rc = Box(Left, Top, Left + Width, Top + 24);

    PawUi_RoundRect(hdc, &rc, PawUi_Scale(Ui, 6), Ui->Accent, Ui->Accent, Down ? 256 : 0, Down ? Ui->Accent : Ui->Line, 256);
    PawUi_Text(Ui, hdc, Ui->Font, Down ? PawUi_ReadableOn(Ui->Accent) : Ui->Text, Name, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

/* x and y from -1000 to 1000, down is positive */
static void
Stick(HDC hdc, INT Left, INT Top, PCWSTR Name, INT x, INT y)
{
    PCPAWUI Ui = &g.Ui;
    RECT rc = Box(Left, Top, Left + 84, Top + 84), Dot;
    INT Radius = (rc.right - rc.left) / 2, Small = PawUi_Scale(Ui, 9);
    INT cx = rc.left + Radius, cy = rc.top + Radius;

    PawUi_RoundRect(hdc, &rc, Radius, Ui->Face, Ui->Face, 0, Ui->Line, 256);
    cx += MulDiv(x, Radius - Small, 1000);
    cy += MulDiv(y, Radius - Small, 1000);
    SetRect(&Dot, cx - Small, cy - Small, cx + Small, cy + Small);
    PawUi_RoundRect(hdc, &Dot, Small, Ui->Accent, Ui->Accent, 256, Ui->Accent, 256);
    rc = Box(Left - 10, Top + 86, Left + 94, Top + 104);
    PawUi_Text(Ui, hdc, Ui->Small, Ui->Dim, Name, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

static void
Trigger(HDC hdc, INT Left, INT Top, PCWSTR Name, INT Permille)
{
    RECT rc = Box(Left, Top, Left + 170, Top + 18);

    PawUi_Text(&g.Ui, hdc, g.Ui.Font, g.Ui.Text, Name, &rc, 0);
    rc = Box(Left, Top + 21, Left + 170, Top + 27);
    PawUi_Bar(&g.Ui, hdc, &rc, Permille, g.Ui.Accent);
}

static void
PaintPlayer(HDC hdc, const PAD *Pad)
{
    static const struct { WORD Bit; SHORT Left, Top, Width; PCWSTR Xbox, PlayStation; } Chips[] =
    {
        { XINPUT_GAMEPAD_A, 0, 0, 62, L"A", L"Cross" },
        { XINPUT_GAMEPAD_B, 66, 0, 62, L"B", L"Circle" },
        { XINPUT_GAMEPAD_X, 132, 0, 62, L"X", L"Square" },
        { XINPUT_GAMEPAD_Y, 198, 0, 62, L"Y", L"Triangle" },
        { XINPUT_GAMEPAD_LEFT_SHOULDER, 276, 0, 68, L"LB", L"L1" },
        { XINPUT_GAMEPAD_RIGHT_SHOULDER, 348, 0, 68, L"RB", L"R1" },
        { XINPUT_GAMEPAD_DPAD_UP, 0, 28, 62, L"Up", NULL },
        { XINPUT_GAMEPAD_DPAD_DOWN, 66, 28, 62, L"Down", NULL },
        { XINPUT_GAMEPAD_DPAD_LEFT, 132, 28, 62, L"Left", NULL },
        { XINPUT_GAMEPAD_DPAD_RIGHT, 198, 28, 62, L"Right", NULL },
        { XINPUT_GAMEPAD_BACK, 276, 28, 68, L"View", L"Share" },
        { XINPUT_GAMEPAD_START, 348, 28, 68, L"Menu", L"Options" },
        { XINPUT_GAMEPAD_LEFT_THUMB, 0, 56, 128, L"Left stick, pressed", L"L3" },
        { XINPUT_GAMEPAD_RIGHT_THUMB, 132, 56, 128, L"Right stick, pressed", L"R3" },
    };
    const XINPUT_GAMEPAD *x = &g.State.x;
    UINT i;

    Stick(hdc, LEFT + 10, 98, L"Left stick", MulDiv(x->sThumbLX, 1000, 32767), -MulDiv(x->sThumbLY, 1000, 32767));
    Stick(hdc, LEFT + 126, 98, L"Right stick", MulDiv(x->sThumbRX, 1000, 32767), -MulDiv(x->sThumbRY, 1000, 32767));
    Trigger(hdc, RIGHT - 170, 104, Pad->PlayStation ? L"L2" : L"Left trigger", MulDiv(x->bLeftTrigger, 1000, 255));
    Trigger(hdc, RIGHT - 170, 148, Pad->PlayStation ? L"R2" : L"Right trigger", MulDiv(x->bRightTrigger, 1000, 255));
    for (i = 0; i < _countof(Chips); i++)
    {
        Chip(hdc, LEFT + Chips[i].Left, 212 + Chips[i].Top, Chips[i].Width,
             Pad->PlayStation == 5 && Chips[i].Bit == XINPUT_GAMEPAD_BACK ? L"Create" :
             Pad->PlayStation && Chips[i].PlayStation ? Chips[i].PlayStation : Chips[i].Xbox, (x->wButtons & Chips[i].Bit) != 0);
    }
}

static void
PaintOther(HDC hdc, const PAD *Pad)
{
    static const PCWSTR Ways[] = { L"Up", L"Right", L"Down", L"Left" };
    const DIJOYSTATE *d = &g.State.d;
    WCHAR Number[8];
    DWORD Way = g.State.There ? d->rgdwPOV[0] : ~0u;
    UINT i;

    Stick(hdc, LEFT + 10, 98, L"X and Y", d->lX, d->lY);
    if (Pad->Axes > 2)
        Stick(hdc, LEFT + 126, 98, L"Z and turn", d->lZ, d->lRz);
    if (Pad->Axes > 4)
        Stick(hdc, LEFT + 242, 98, L"X and Y turn", d->lRx, d->lRy);
    for (i = 0; i < 4; i++)
    {
        /* hundredths of a degree, clockwise from up; in between two of them are down */
        DWORD Off = (Way + 36000 - i * 9000) % 36000;
        Chip(hdc, RIGHT - 62, 98 + i * 27, 62, Ways[i], LOWORD(Way) != 0xFFFF && (Off <= 4500 || Off >= 31500));
    }
    for (i = 0; i < Pad->Buttons; i++)
    {
        wsprintfW(Number, L"%u", i + 1);
        Chip(hdc, LEFT + (i % 12) * 35, 212 + (i / 12) * 28, 31, Number, (d->rgbButtons[i] & 0x80) != 0);
    }
}

static void
Paint(HDC hdc, const RECT *Client)
{
    PCPAWUI Ui = &g.Ui;
    const PAD *Pad = g.Count ? &g.Pads[g.Chosen] : NULL;
    WCHAR Text[160];
    RECT rc;
    INT i;

    FillRect(hdc, Client, Ui->FaceBrush);

    for (i = 0; i < g.Count; i++)
    {
        UINT State = ItemState(i) | (i == g.Chosen ? PAWUI_CHOSEN : 0) | (g.Focus && i == g.Chosen ? PAWUI_FOCUS : 0);
        rc = Place(i);
        PawUi_Row(Ui, hdc, &rc, State);
        InflateRect(&rc, -PawUi_Scale(Ui, 12), 0);
        PawUi_Text(Ui, hdc, Ui->Bold, PawUi_RowText(Ui, State), g.Pads[i].Name, &rc, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    }

    rc = Box(LEFT, 10, RIGHT, 44);
    if (!Pad)
    {
        PawUi_Text(Ui, hdc, Ui->Title, Ui->Text, L"No controller yet", &rc, 0);
        rc = Box(LEFT, 48, RIGHT, 100);
        PawUi_Text(Ui, hdc, Ui->Font, Ui->Dim, g.HaveBluetooth ?
                   L"Plug one in, and it shows up here by itself. A wireless one has to be connected by Bluetooth first." :
                   L"Plug one in, and it shows up here by itself.", &rc, DT_WORDBREAK);
        rc = Place(ITEM_BLUETOOTH);
        if (rc.right)
            PawUi_Button(Ui, hdc, &rc, L"Connect by Bluetooth", PAWUI_DO, ItemState(ITEM_BLUETOOTH));
    }
    else
    {
        PawUi_Text(Ui, hdc, Ui->Title, Ui->Text, Pad->Name, &rc, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        rc = Box(LEFT, 44, RIGHT, 64);
        if (Pad->Player >= 0)
            wsprintfW(Text, L"Player %d%s. Games take it for an Xbox controller.", Pad->Player + 1, Pad->Wireless ? L", wireless" : L"");
        else
            lstrcpyW(Text, L"Many newer games only know Xbox controllers and may not notice this one.");
        PawUi_Text(Ui, hdc, Ui->Small, Ui->Dim, Text, &rc, 0);

        rc = Box(LEFT, 70, RIGHT, 90);
        PawUi_Heading(Ui, hdc, &rc, L"Press something, it lights up here");
        if (Pad->Player >= 0)
            PaintPlayer(hdc, Pad);
        else
            PaintOther(hdc, Pad);

        rc = Place(ITEM_SHAKE);
        if (rc.right)
            PawUi_Button(Ui, hdc, &rc, L"Make it rumble", PAWUI_DO, ItemState(ITEM_SHAKE));
    }

    rc = Box(LEFT, 356, RIGHT, 376);
    PawUi_Heading(Ui, hdc, &rc, L"PlayStation controllers");
    rc = Box(LEFT, 384, RIGHT - 48, 404);
    PawUi_Text(Ui, hdc, Ui->Bold, Ui->Text, L"Work like Xbox controllers in games", &rc, 0);
    rc = Box(LEFT, 404, RIGHT - 48, 444);
    PawUi_Text(Ui, hdc, Ui->Font, g.SwitchFailed ? Ui->Danger : Ui->Dim,
               g.SwitchFailed ? L"That didn't work. Only an administrator can change this." :
               g.AsXbox ? L"On. Turn it off if a game notices them twice. Counts for games you start from now on." :
                          L"Off. Only games that know PlayStation controllers notice them. Counts for games you start from now on.",
               &rc, DT_WORDBREAK);
    rc = Place(ITEM_SWITCH);
    PawUi_Switch(Ui, hdc, &rc, (g.AsXbox ? PAWUI_CHOSEN : 0) | ItemState(ITEM_SWITCH));
}

/* ---- The window ---- */

static void
Choose(INT Pad)
{
    if (Pad < 0 || Pad >= g.Count || Pad == g.Chosen)
        return;
    g.Chosen = Pad;
    ZeroMemory(&g.State, sizeof(g.State));
    InvalidateRect(g.hWnd, NULL, FALSE);
}

static void
Click(INT Item)
{
    if (Item >= 0 && Item < MAX_PADS)
        Choose(Item);
    else if (Item == ITEM_SHAKE)
        Shake(TRUE);
    else if (Item == ITEM_SWITCH)
        ToggleSwitch();
    else if (Item == ITEM_BLUETOOTH)
        ShellExecuteW(g.hWnd, NULL, L"control.exe", L"bthprops.cpl", NULL, SW_SHOWNORMAL);
}

static INT
ItemAt(LPARAM lParam)
{
    POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    INT i;

    for (i = 0; i < ITEM_COUNT; i++)
    {
        RECT rc = Place(i);
        if (PtInRect(&rc, pt))
            return i;
    }
    return -1;
}

/* The whole window, title bar included. Grows with Large letters. */
static SIZE
FullSize(void)
{
    RECT rc = { 0, 0, PawUi_Scale(&g.Ui, WIDTH), PawUi_Scale(&g.Ui, HEIGHT) };
    SIZE Size;

    AdjustWindowRect(&rc, WINDOW_STYLE, FALSE);
    Size.cx = rc.right - rc.left;
    Size.cy = rc.bottom - rc.top;
    return Size;
}

static LRESULT CALLBACK
WindowProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    switch (Msg)
    {
        case WM_CREATE:
            g.hWnd = hWnd;
            PawUi_Load(&g.Ui, hWnd);
            ReadSwitch();
            Look();
            SetTimer(hWnd, TIMER_POLL, 30, NULL);
            SetTimer(hWnd, TIMER_LOOK, 1000, NULL);
            return 0;

        case WM_TIMER:
            if (wParam == TIMER_POLL)
            {
                if (Read())
                    InvalidateRect(hWnd, NULL, FALSE);
            }
            else if (wParam == TIMER_CALM)
                Shake(FALSE);
            else if (CountPlayers() != g.Players)
                Look();
            return 0;

        case WM_DEVICECHANGE:
            if (wParam == DBT_DEVNODES_CHANGED || wParam == DBT_DEVICEARRIVAL || wParam == DBT_DEVICEREMOVECOMPLETE)
            {
                g.Players = ~0u;                            /* changes come in bunches: look when they are over */
                SetTimer(hWnd, TIMER_LOOK, 1000, NULL);
            }
            return TRUE;

        case WM_THEMECHANGED:
        case WM_SYSCOLORCHANGE:
        case WM_SETTINGCHANGE:
        {
            SIZE Size;

            PawUi_Load(&g.Ui, hWnd);
            Size = FullSize();
            SetWindowPos(hWnd, NULL, 0, 0, Size.cx, Size.cy, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            InvalidateRect(hWnd, NULL, FALSE);
            break;
        }

        case WM_ERASEBKGND:
            return 1;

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
            INT Hot = -1;

            if (Msg == WM_MOUSEMOVE)
            {
                TRACKMOUSEEVENT Track = { sizeof(Track), TME_LEAVE, hWnd, 0 };
                TrackMouseEvent(&Track);
                Hot = ItemAt(lParam);
            }
            if (Hot != g.Hot)
            {
                g.Hot = Hot;
                InvalidateRect(hWnd, NULL, FALSE);
            }
            return 0;
        }

        case WM_LBUTTONDOWN:
            g.Focus = FALSE;
            Click(ItemAt(lParam));
            return 0;

        case WM_KEYDOWN:
            g.Focus = TRUE;
            if (wParam == VK_ESCAPE)
                DestroyWindow(hWnd);
            else if (wParam == VK_UP || wParam == VK_DOWN)
                Choose(g.Chosen + (wParam == VK_UP ? -1 : 1));
            else if (wParam == VK_RETURN)
                Click(g.Count ? ITEM_SHAKE : ITEM_BLUETOOTH);
            else if (wParam == VK_SPACE)
                ToggleSwitch();
            return 0;

        case WM_DESTROY:
            KillTimer(hWnd, TIMER_POLL);
            KillTimer(hWnd, TIMER_LOOK);
            Shake(FALSE);
            CloseDevices(g.Pads, g.Count);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

void
ShowControllers(HINSTANCE hInstance, HWND hParent)
{
    WCHAR Title[64], Path[MAX_PATH];
    WNDCLASSW Class = { 0 };
    HWND hWnd = FindWindowW(WINDOW_CLASS, NULL);
    SIZE Size;
    MSG Msg;

    if (hWnd || g.hWnd)
    {
        if (hWnd && IsIconic(hWnd))
            ShowWindow(hWnd, SW_RESTORE);
        SetForegroundWindow(hWnd);
        return;
    }
    ZeroMemory(&g, sizeof(g));
    g.Hot = -1;
    g.GetCapabilitiesEx = (GET_CAPABILITIES_EX)GetProcAddress(GetModuleHandleW(L"xinput1_3.dll"), (LPCSTR)108);
    if (FAILED(DirectInput8Create(hInstance, DIRECTINPUT_VERSION, &IID_IDirectInput8W, (void **)&g.Input, NULL)))
        g.Input = NULL;
    GetSystemDirectoryW(Path, _countof(Path) - 16);
    lstrcatW(Path, L"\\bthserv.exe");      /* without it the Bluetooth window can't connect anything */
    g.HaveBluetooth = GetFileAttributesW(Path) != INVALID_FILE_ATTRIBUTES;

    Class.lpfnWndProc = WindowProc;
    Class.hInstance = hInstance;
    Class.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    Class.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_CPLSYSTEM));
    Class.lpszClassName = WINDOW_CLASS;
    RegisterClassW(&Class);

    if (!LoadStringW(hInstance, IDS_CPLSYSTEMNAME, Title, _countof(Title)))
        lstrcpyW(Title, L"Game Controllers");
    PawUi_Load(&g.Ui, NULL);
    Size = FullSize();
    if (CreateWindowExW(0, WINDOW_CLASS, Title, WINDOW_STYLE, CW_USEDEFAULT, CW_USEDEFAULT,
                        Size.cx, Size.cy, hParent, NULL, hInstance, NULL))
    {
        ShowWindow(g.hWnd, SW_SHOWNORMAL);
        SetForegroundWindow(g.hWnd);
        while (GetMessageW(&Msg, NULL, 0, 0) > 0)
        {
            TranslateMessage(&Msg);
            DispatchMessageW(&Msg);
        }
    }
    if (g.Input)
        IDirectInput8_Release(g.Input);
    PawUi_Free(&g.Ui);
    g.hWnd = NULL;
    UnregisterClassW(WINDOW_CLASS, hInstance);
}
