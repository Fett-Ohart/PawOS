/*
 * PROJECT:     PawOS Bluetooth window
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Finding, pairing and forgetting Bluetooth gadgets
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * It only shows and asks. The work is done by the Bluetooth service, see base/services/bthserv/pipe.c for the words
 * the two speak. How the window should look: media/pawos/STYLE.md.
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <winnls.h>
#include <wingdi.h>
#include <winuser.h>
#include <windowsx.h>
#include <commctrl.h>
#include <reactos/pawui.h>

#include "resource.h"

#define WINDOW_CLASS    L"PawBluetoothWindow"
#define PIPE            L"\\\\.\\pipe\\PawBluetooth"
#define MAX_GADGETS     60
#define WM_NEWS         (WM_APP + 1)    /* lParam: a STATE, ours to free */
#define TIMER_LOOK      1

/* ---- What the service tells ---- */

typedef struct
{
    WCHAR Address[20];
    INT Type;
    BOOL Paired, Connected, Ready, Busy;
    INT Battery;                /* -1: unknown */
    INT Microphone;             /* 0: none, 1: not wanted, 2: there, 3: a program listens */
    WCHAR Kind[12], Name[128], Trouble[160];
} GADGET;

enum { ASK_NOTHING, ASK_YESNO, ASK_CONFIRM, ASK_TYPE, ASK_SHOW };

typedef struct
{
    LONG Number;
    BOOL Service, Adapter, Power, Scanning;
    WCHAR Name[64];
    INT Ask;
    WCHAR AskAddress[20], AskValue[32];
    INT AskType;
    INT Count;
    GADGET Gadgets[MAX_GADGETS];
} STATE;

/* What can be clicked. Place() makes the list anew whenever something changes, painting and the mouse both use it. */
enum { DO_NOTHING, DO_POWER, DO_CHOOSE, DO_PAIR, DO_CONNECT, DO_DISCONNECT, DO_FORGET, DO_MICROPHONE, DO_YES, DO_NO };
typedef struct { RECT rc; INT What, Gadget; PCWSTR Text; UINT Kind; } SPOT;

/* Shared by the window and the thread that waits for news; whoever is last throws it away */
typedef struct
{
    HWND hWnd;
    LONG Users, Closing;
} LINE;

typedef struct
{
    HWND hWnd, hEdit;
    LINE *Line;
    PAWUI Ui;
    STATE *State;
    SPOT Spots[MAX_GADGETS * 4 + 8];
    INT Count, Hot, Focus, Height, Scroll;
    BOOL Keys;                  /* moved with the keyboard: show where it is */
    INT Forget;                 /* the first click on Forget asks, the second does it */
    WCHAR Chosen[20], Asked[56];
    RECT rcEdit;
} WINDOW;

static WINDOW *g_Window;        /* only one at a time */

/* ---- Talking to the service ---- */

static INT
Talk(HANDLE hPipe, PCWSTR Line, PWSTR Answer, INT Room)
{
    static const DWORD Size = 32768;
    CHAR Out[512], *In;
    DWORD Read = 0, Written;
    INT Length = WideCharToMultiByte(CP_UTF8, 0, Line, -1, Out, sizeof(Out), NULL, NULL);

    if (Length < 2 || !WriteFile(hPipe, Out, Length - 1, &Written, NULL))
        return -1;
    In = malloc(Size);
    if (!In)
        return -1;
    if (!ReadFile(hPipe, In, Size - 1, &Read, NULL))
    {
        free(In);
        return -1;
    }
    In[Read] = 0;
    Length = !strncmp(In, "no", 2) ? 1 : 0;
    if (Answer && !MultiByteToWideChar(CP_UTF8, 0, In, -1, Answer, Room))
        Length = -1;
    free(In);
    return Length;
}

static HANDLE
Dial(VOID)
{
    HANDLE hPipe;
    DWORD Mode = PIPE_READMODE_MESSAGE;

    for (;;)
    {
        hPipe = CreateFileW(PIPE, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
        if (hPipe != INVALID_HANDLE_VALUE)
        {
            SetNamedPipeHandleState(hPipe, &Mode, NULL, NULL);
            return hPipe;
        }
        if (GetLastError() != ERROR_PIPE_BUSY || !WaitNamedPipeW(PIPE, 2000))
            return NULL;
    }
}

/* Threads may outlive the window for a moment, so each holds on to this DLL and lets go at its very end */
static HMODULE
Hold(VOID)
{
    HMODULE hModule = NULL;

    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (PCWSTR)Hold, &hModule);
    return hModule;
}

static BOOL
Start(LPTHREAD_START_ROUTINE Routine, PVOID Parameter)
{
    HMODULE hModule = Hold();
    HANDLE hThread = CreateThread(NULL, 0, Routine, Parameter, 0, NULL);

    if (!hThread)
    {
        FreeLibrary(hModule);
        return FALSE;
    }
    CloseHandle(hThread);
    return TRUE;
}

static VOID
End(VOID)
{
    HMODULE hModule = Hold();

    FreeLibrary(hModule); /* the one from just now */
    FreeLibraryAndExitThread(hModule, 0);
}

static DWORD WINAPI
SayThread(PVOID Parameter)
{
    HANDLE hPipe = Dial();

    if (hPipe)
    {
        Talk(hPipe, Parameter, NULL, 0);
        CloseHandle(hPipe);
    }
    free(Parameter);
    End();
    return 0;
}

/* Some of these take seconds, so the window doesn't wait. What came of it shows in the next state. */
static VOID
Say(PCWSTR Format, ...)
{
    WCHAR Line[256];
    PWSTR Copy;
    va_list Arguments;

    va_start(Arguments, Format);
    _vsnwprintf(Line, ARRAYSIZE(Line) - 1, Format, Arguments);
    va_end(Arguments);
    Line[ARRAYSIZE(Line) - 1] = 0;
    Copy = _wcsdup(Line);
    if (!Copy)
        return;
    if (!Start(SayThread, Copy))
        free(Copy);
}

static VOID
Take(PWSTR To, INT Room, PCWSTR From, SIZE_T Length)
{
    Length = min(Length, (SIZE_T)Room - 1);
    memcpy(To, From, Length * sizeof(WCHAR));
    To[Length] = 0;
}

static STATE *
Understand(PWSTR Text)
{
    STATE *State = calloc(1, sizeof(*State));
    PWSTR Line, Next, Bar, Bar2;
    INT Scanning, Open, Rssi, Read;

    if (!State)
        return NULL;
    State->Service = TRUE;
    for (Line = Text; *Line; Line = Next)
    {
        Next = Line + wcscspn(Line, L"\n");
        if (*Next)
            *Next++ = 0;
        Read = 0;
        if (swscanf(Line, L"number %ld", &State->Number) == 1)
            continue;
        if (swscanf(Line, L"adapter %d %d %d %d %n", &State->Adapter, &State->Power, &Scanning, &Open, &Read) >= 4 && Read)
        {
            State->Scanning = Scanning;
            Take(State->Name, ARRAYSIZE(State->Name), Line + Read, wcslen(Line + Read));
        }
        else if (!wcsncmp(Line, L"question ", 9))
        {
            if (swscanf(Line, L"question %d %19s %d %31s", &State->Ask, State->AskAddress, &State->AskType, State->AskValue) < 3)
                State->Ask = ASK_NOTHING;
        }
        else if (State->Count < MAX_GADGETS && !wcsncmp(Line, L"gadget ", 7))
        {
            GADGET *Gadget = &State->Gadgets[State->Count];

            if (swscanf(Line, L"gadget %19s %d %d %d %d %d %d %d %n", Gadget->Address, &Gadget->Type, &Gadget->Paired, &Gadget->Connected,
                        &Gadget->Ready, &Gadget->Busy, &Rssi, &Gadget->Battery, &Read) < 8 || !Read)
                continue;
            Line += Read;
            Bar = wcschr(Line, L'|');
            Bar2 = Bar ? wcsrchr(Bar + 1, L'|') : NULL; /* a name may have such a line in it */
            if (!Bar2)
                continue;
            Take(Gadget->Kind, ARRAYSIZE(Gadget->Kind), Line, Bar - Line);
            Take(Gadget->Name, ARRAYSIZE(Gadget->Name), Bar + 1, Bar2 - Bar - 1);
            Take(Gadget->Trouble, ARRAYSIZE(Gadget->Trouble), Bar2 + 1, wcslen(Bar2 + 1));
            State->Count++;
        }
        else if (State->Count)
            swscanf(Line, L"microphone %d", &State->Gadgets[State->Count - 1].Microphone);
    }
    return State;
}

static VOID
HangUp(LINE *Phone)
{
    if (!InterlockedDecrement(&Phone->Users))
        free(Phone);
}

static DWORD WINAPI
ListenThread(PVOID Parameter)
{
    LINE *Phone = Parameter;
    HANDLE hPipe = NULL;
    PWSTR Text = malloc(32768 * sizeof(WCHAR));
    WCHAR Line[32] = L"state";
    STATE *State;
    INT i;

    while (Text && !Phone->Closing)
    {
        State = NULL;
        if (!hPipe)
            hPipe = Dial();
        if (hPipe && !Talk(hPipe, Line, Text, 32768))
            State = Understand(Text);
        else if (hPipe)
        {
            CloseHandle(hPipe);
            hPipe = NULL;
        }
        if (State)
            _snwprintf(Line, ARRAYSIZE(Line), L"wait %ld", State->Number);
        else
        {
            wcscpy(Line, L"state");
            State = calloc(1, sizeof(*State)); /* nobody there */
        }
        i = State && State->Service;
        if (Phone->Closing || !State || !PostMessageW(Phone->hWnd, WM_NEWS, 0, (LPARAM)State))
            free(State);
        if (!i)
            Sleep(1000);
    }
    if (hPipe)
        CloseHandle(hPipe);
    free(Text);
    HangUp(Phone);
    End();
    return 0;
}

/* ---- Where everything is ---- */

#define S(n) PawUi_Scale(&Window->Ui, n)

static VOID
Spot(WINDOW *Window, INT Left, INT Top, INT Right, INT Bottom, INT What, INT Gadget, PCWSTR Text, UINT Kind)
{
    SPOT *New = &Window->Spots[Window->Count];

    if (Window->Count >= ARRAYSIZE(Window->Spots))
        return;
    SetRect(&New->rc, Left, Top, Right, Bottom);
    New->What = What;
    New->Gadget = Gadget;
    New->Text = Text;
    New->Kind = Kind;
    Window->Count++;
}

static INT
TextWidth(WINDOW *Window, PCWSTR Text)
{
    HDC hdc = GetDC(Window->hWnd);
    HGDIOBJ hOld = SelectObject(hdc, Window->Ui.Bold);
    SIZE Size = { 0 };

    GetTextExtentPoint32W(hdc, Text, wcslen(Text), &Size);
    SelectObject(hdc, hOld);
    ReleaseDC(Window->hWnd, hdc);
    return Size.cx;
}

/* Buttons from the right to the left; returns where the next one ends */
static INT
Button(WINDOW *Window, INT Right, INT Top, INT What, INT Gadget, PCWSTR Text, UINT Kind)
{
    INT Width = max(S(84), TextWidth(Window, Text) + S(28));

    Spot(Window, Right - Width, Top, Right, Top + S(30), What, Gadget, Text, Kind);
    return Right - Width - S(8);
}

static const GADGET *
GadgetAt(const STATE *State, PCWSTR Address, INT Type)
{
    INT i;

    for (i = 0; State && i < State->Count; ++i)
    {
        if (!wcscmp(State->Gadgets[i].Address, Address) && (Type < 0 || State->Gadgets[i].Type == Type))
            return &State->Gadgets[i];
    }
    return NULL;
}

static BOOL
Asking(const STATE *State)
{
    return State && State->Ask != ASK_NOTHING;
}

/* A small line drawing, 24 x 24, no badge behind it */
static VOID
DrawKind(WINDOW *Window, HDC hdc, INT x, INT y, PCWSTR Kind, COLORREF Color)
{
    /* x, y, width, height, radius, filled */
    static const signed char Keyboard[][6] = { { 0, 5, 24, 15, 3, 0 }, { 4, 9, 2, 2, 1, 1 }, { 8, 9, 2, 2, 1, 1 }, { 12, 9, 2, 2, 1, 1 }, { 17, 9, 2, 2, 1, 1 }, { 6, 14, 12, 2, 1, 1 }, { 0 } };
    static const signed char Mouse[][6] = { { 5, 1, 14, 22, 7, 0 }, { 11, 5, 2, 5, 1, 1 }, { 0 } };
    static const signed char Phone[][6] = { { 6, 1, 13, 22, 3, 0 }, { 11, 19, 3, 2, 1, 1 }, { 0 } };
    static const signed char Computer[][6] = { { 3, 4, 18, 13, 2, 0 }, { 0, 18, 24, 2, 1, 1 }, { 0 } };
    static const signed char Pad[][6] = { { 0, 5, 24, 14, 7, 0 }, { 5, 11, 6, 2, 0, 1 }, { 7, 9, 2, 6, 0, 1 }, { 15, 12, 2, 2, 1, 1 }, { 18, 9, 2, 2, 1, 1 }, { 0 } };
    static const signed char Watch[][6] = { { 5, 5, 14, 14, 4, 0 }, { 8, 1, 8, 3, 1, 1 }, { 8, 20, 8, 3, 1, 1 }, { 11, 8, 2, 5, 0, 1 }, { 0 } };
    static const signed char Sound[][6] = { { 3, 3, 18, 18, 9, 0 }, { 1, 12, 5, 9, 2, 1 }, { 18, 12, 5, 9, 2, 1 }, { 0 } };
    static const signed char Other[][6] = { { 4, 4, 16, 16, 8, 0 }, { 10, 10, 4, 4, 2, 1 }, { 0 } };
    const signed char (*Shape)[6] = !wcscmp(Kind, L"keyboard") ? Keyboard : !wcscmp(Kind, L"mouse") ? Mouse : !wcscmp(Kind, L"phone") ? Phone :
                                    !wcscmp(Kind, L"computer") ? Computer : !wcscmp(Kind, L"pad") ? Pad : !wcscmp(Kind, L"watch") ? Watch :
                                    !wcscmp(Kind, L"sound") ? Sound : Other;
    RECT rc;

    for (; (*Shape)[2]; ++Shape)
    {
        INT Saved = SaveDC(hdc);

        SetRect(&rc, x + S((*Shape)[0]), y + S((*Shape)[1]), x + S((*Shape)[0] + (*Shape)[2]), y + S((*Shape)[1] + (*Shape)[3]));
        if (Shape == Sound) /* only the band over the head */
            IntersectClipRect(hdc, rc.left, rc.top, rc.right, y + S(13));
        PawUi_RoundRect(hdc, &rc, S((*Shape)[4]), Color, Color, (*Shape)[5] ? 256 : 0, Color, 256);
        if (!(*Shape)[5]) /* two lines thick */
        {
            InflateRect(&rc, -1, -1);
            PawUi_RoundRect(hdc, &rc, S((*Shape)[4]) - 1, Color, Color, 0, Color, 200);
        }
        RestoreDC(hdc, Saved);
    }
}

/* hdc: also paints. The same walk decides both, so a button is always where it looks to be. */
static VOID
Walk(WINDOW *Window, HDC hdc)
{
    PCPAWUI Ui = &Window->Ui;
    const STATE *State = Window->State;
    RECT rcClient, rc;
    INT Left = S(24), Right, y, i, Part, Found, State2;
    WCHAR Text[400];

    GetClientRect(Window->hWnd, &rcClient);
    Right = rcClient.right - S(24);
    Window->Count = 0;
    y = S(14) - Window->Scroll;
    SetRectEmpty(&Window->rcEdit);

#define WRITE(font, color, text, l, t, r, h, flags) \
    do { if (hdc) { SetRect(&rc, l, t, r, (t) + (h)); PawUi_Text(Ui, hdc, font, color, text, &rc, flags); } } while (0)

    WRITE(Ui->Title, Ui->Text, L"Bluetooth", Left, y, Right - S(50), S(34), 0);
    if (State && State->Adapter)
        Spot(Window, Right - S(36), y + S(8), Right, y + S(28), DO_POWER, 0, NULL, 0);
    y += S(34);

    if (!State)
        Text[0] = 0;
    else if (!State->Service)
        wcscpy(Text, L"The Bluetooth service isn't running.");
    else if (!State->Adapter)
        wcscpy(Text, L"No Bluetooth found in this PC.");
    else if (!State->Power)
        wcscpy(Text, L"Off");
    else
        _snwprintf(Text, ARRAYSIZE(Text), L"On. Others can see this PC as \"%s\".", State->Name);
    WRITE(Ui->Font, Ui->Dim, Text, Left, y, Right, S(20), 0);
    y += S(20);

    if (!State || !State->Adapter)
    {
        if (State && State->Service)
        {
            y += S(18);
            WRITE(Ui->Font, Ui->Text, L"If yours is a little plug, put it into a USB port and it shows up here by itself. If it is built in, "
                  L"check that it isn't switched off, some laptops have a key for that. A few kinds don't work in PawOS yet.",
                  Left, y, Right, S(90), DT_WORDBREAK | DT_NOPREFIX);
            y += S(90);
        }
        goto Done;
    }

    if (Asking(State))
    {
        const GADGET *Gadget = GadgetAt(State, State->AskAddress, State->AskType);
        PCWSTR Name = Gadget && Gadget->Name[0] ? Gadget->Name : L"this gadget";

        y += S(18);
        if (hdc)
        {
            SetRect(&rc, Left, y, Right, y + S(20));
            PawUi_Heading(Ui, hdc, &rc, L"Pairing");
        }
        y += S(32);
        switch (State->Ask)
        {
            case ASK_YESNO: _snwprintf(Text, ARRAYSIZE(Text), L"Pair with %s? Say yes only if it's yours.", Name); break;
            case ASK_CONFIRM: _snwprintf(Text, ARRAYSIZE(Text), L"Does %s show the same number?", Name); break;
            case ASK_TYPE: _snwprintf(Text, ARRAYSIZE(Text), L"Type the number that %s shows, or the one in its booklet. Often it is 0000.", Name); break;
            default: _snwprintf(Text, ARRAYSIZE(Text), L"Type this number on %s, then press Enter there.", Name); break;
        }
        Text[ARRAYSIZE(Text) - 1] = 0;
        WRITE(Ui->Font, Ui->Text, Text, Left, y, Right, S(44), DT_WORDBREAK | DT_NOPREFIX);
        y += S(48);
        if (State->Ask == ASK_CONFIRM || State->Ask == ASK_SHOW)
        {
            WRITE(Ui->Title, Ui->Accent, State->AskValue, Left, y, Right, S(40), 0);
            y += S(52);
        }
        if (State->Ask == ASK_TYPE)
        {
            SetRect(&Window->rcEdit, Left, y, Left + S(200), y + S(30));
            if (hdc)
                PawUi_RoundRect(hdc, &Window->rcEdit, S(6), Ui->Page, Ui->Page, 256, Ui->Line, 256);
            y += S(46);
        }
        i = Left + max(S(84), TextWidth(Window, L"It matches") + S(28));
        if (State->Ask != ASK_SHOW)
        {
            Button(Window, i, y, DO_YES, 0, State->Ask == ASK_CONFIRM ? L"It matches" : State->Ask == ASK_YESNO ? L"Pair" : L"OK", PAWUI_DO);
            i += S(8) + max(S(84), TextWidth(Window, L"Cancel") + S(28));
        }
        Button(Window, i, y, DO_NO, 0, State->Ask == ASK_CONFIRM ? L"No" : L"Cancel", PAWUI_PLAIN);
        y += S(38);
        goto Done;
    }

    for (Part = 0; Part < 2; ++Part)
    {
        if (Part && !State->Power)
            break;
        for (i = Found = 0; i < State->Count; ++i)
            Found += State->Gadgets[i].Paired == !Part;
        if (!Part && !Found)
            continue;
        y += S(18);
        if (hdc)
        {
            SetRect(&rc, Left, y, Right, y + S(20));
            PawUi_Heading(Ui, hdc, &rc, Part ? L"Close by" : L"Your gadgets");
        }
        y += S(26);
        for (i = 0; i < State->Count; ++i)
        {
            const GADGET *Gadget = &State->Gadgets[i];
            BOOL Chosen = !wcscmp(Gadget->Address, Window->Chosen);
            INT Row = Window->Count, End = Right - S(8);
            COLORREF Color;

            if (Gadget->Paired == Part)
                continue;
            Spot(Window, Left - S(12), y, Right + S(4), y + S(52), DO_CHOOSE, i, NULL, 0);
            State2 = (Chosen ? PAWUI_CHOSEN : 0) | (Window->Hot == Row ? PAWUI_HOT : 0);
            if (Window->Hot > Row && Window->Hot < Window->Count + 2 && Window->Spots[Window->Hot].Gadget == i)
                State2 |= PAWUI_HOT;
            Color = PawUi_RowText(Ui, State2);
            if (hdc)
            {
                rc = Window->Spots[Row].rc;
                PawUi_Row(Ui, hdc, &rc, State2);
            }
            if (Part)
            {
                if (!Gadget->Busy)
                    End = Button(Window, End, y + S(11), DO_PAIR, i, L"Pair", PAWUI_PLAIN);
            }
            else if (Chosen)
            {
                End = Button(Window, End, y + S(11), DO_FORGET, i, Window->Forget ? L"Really forget" : L"Forget", Window->Forget ? PAWUI_DANGER : PAWUI_PLAIN);
                if (State->Power && !Gadget->Busy)
                    End = Button(Window, End, y + S(11), Gadget->Connected ? DO_DISCONNECT : DO_CONNECT, i, Gadget->Connected ? L"Disconnect" : L"Connect", PAWUI_PLAIN);
            }
            if (Gadget->Busy)
                wcscpy(Text, Part ? L"Pairing..." : L"Connecting...");
            else if (Gadget->Trouble[0])
                wcscpy(Text, Gadget->Trouble);
            else if (Part)
                wcscpy(Text, !wcscmp(Gadget->Kind, L"keyboard") ? L"Keyboard" : !wcscmp(Gadget->Kind, L"mouse") ? L"Mouse" : !wcscmp(Gadget->Kind, L"pad") ? L"Game controller" :
                       !wcscmp(Gadget->Kind, L"sound") ? L"Headphones or speaker" : !wcscmp(Gadget->Kind, L"phone") ? L"Phone" : !wcscmp(Gadget->Kind, L"computer") ? L"Computer" :
                       !wcscmp(Gadget->Kind, L"watch") ? L"Watch" : L"Gadget");
            else if (Gadget->Connected && Gadget->Microphone == 3)
                wcscpy(Text, L"Connected, a program is listening");
            else if (Gadget->Connected && Gadget->Battery >= 0)
                _snwprintf(Text, ARRAYSIZE(Text), L"Connected, battery %d%%", Gadget->Battery);
            else
                wcscpy(Text, Gadget->Connected ? L"Connected" : L"Not connected");
            if (hdc)
                DrawKind(Window, hdc, Left + S(2), y + S(14), Gadget->Kind, Gadget->Connected && !(State2 & PAWUI_CHOSEN) ? Ui->Accent : Color);
            WRITE(Ui->Bold, Color, Gadget->Name[0] ? Gadget->Name : Gadget->Address, Left + S(40), y + S(6), End, S(20), 0);
            WRITE(Ui->Font, State2 & PAWUI_CHOSEN ? Color : Ui->Dim, Text, Left + S(40), y + S(26), End, S(20), 0);
            y += S(56);
            if (!Part && Chosen && Gadget->Microphone)
            {
                WRITE(Ui->Font, Ui->Text, L"Use its microphone", Left + S(40), y, Right - S(60), S(20), 0);
                WRITE(Ui->Font, Ui->Dim, Gadget->Microphone > 1 ? L"While a program listens, music sounds like a phone call." : L"Music always keeps its full sound.",
                      Left + S(40), y + S(20), Right - S(60), S(36), DT_WORDBREAK | DT_NOPREFIX);
                Spot(Window, Right - S(44), y + S(2), Right - S(8), y + S(22), DO_MICROPHONE, i, NULL, 0);
                y += S(60);
            }
        }
        if (Part)
        {
            WRITE(Ui->Font, Ui->Dim, Found ? L"Looking for more..." : L"Looking... Put your gadget in pairing mode: most have a button to hold until a light blinks.",
                  Left, y + S(2), Right, S(40), DT_WORDBREAK | DT_NOPREFIX);
            y += S(44);
        }
    }
    if (!State->Power)
    {
        y += S(18);
        WRITE(Ui->Font, Ui->Text, L"Switch it on to find and use your gadgets.", Left, y, Right, S(20), 0);
        y += S(20);
    }

Done:
    Window->Height = y + Window->Scroll + S(14);
#undef WRITE
    for (i = 0; hdc && i < Window->Count; ++i)
    {
        const SPOT *Spot = &Window->Spots[i];
        UINT Hot = (i == Window->Hot ? PAWUI_HOT : 0) | (Window->Keys && i == Window->Focus ? PAWUI_FOCUS : 0);

        rc = Spot->rc;
        if (Spot->What == DO_POWER)
            PawUi_Switch(Ui, hdc, &rc, (State->Power ? PAWUI_CHOSEN : 0) | Hot);
        else if (Spot->What == DO_MICROPHONE)
            PawUi_Switch(Ui, hdc, &rc, (State->Gadgets[Spot->Gadget].Microphone > 1 ? PAWUI_CHOSEN : 0) | Hot);
        else if (Spot->Text)
            PawUi_Button(Ui, hdc, &rc, Spot->Text, Spot->Kind, Hot);
        else if (Hot & PAWUI_FOCUS)
            PawUi_RoundRect(hdc, &rc, S(8), 0, 0, 0, Ui->Accent, 256);
    }
}

/* ---- The window ---- */

static VOID
Fit(WINDOW *Window)
{
    SCROLLINFO Info = { sizeof(Info), SIF_ALL };
    RECT rc;

    GetClientRect(Window->hWnd, &rc);
    Walk(Window, NULL);
    Window->Scroll = max(0, min(Window->Scroll, Window->Height - rc.bottom));
    Info.nMax = Window->Height - 1;
    Info.nPage = rc.bottom;
    Info.nPos = Window->Scroll;
    SetScrollInfo(Window->hWnd, SB_VERT, &Info, TRUE);
    Walk(Window, NULL);

    if (IsRectEmpty(&Window->rcEdit))
        ShowWindow(Window->hEdit, SW_HIDE);
    else
    {
        MoveWindow(Window->hEdit, Window->rcEdit.left + S(8), Window->rcEdit.top + S(6), Window->rcEdit.right - Window->rcEdit.left - S(16), S(19), TRUE);
        if (!IsWindowVisible(Window->hEdit))
        {
            SetWindowTextW(Window->hEdit, L"");
            ShowWindow(Window->hEdit, SW_SHOW);
            SetFocus(Window->hEdit);
        }
    }
    InvalidateRect(Window->hWnd, NULL, FALSE);
}

static VOID
ScrollTo(WINDOW *Window, INT Where)
{
    Window->Scroll = Where;
    Fit(Window);
}

/* While the window is open the PC looks around and can be found. The service stops by itself when nobody asks any more. */
static VOID
Look(WINDOW *Window)
{
    if (Window->State && Window->State->Power && !IsIconic(Window->hWnd) && !Asking(Window->State))
    {
        Say(L"scan on");
        Say(L"open on");
    }
}

static VOID
News(WINDOW *Window, STATE *State)
{
    BOOL Fresh = !Window->State || !Window->State->Power;
    WCHAR Asked[56] = L"";

    free(Window->State);
    Window->State = State;
    if (Fresh)
        Look(Window);
    if (Asking(State))
        _snwprintf(Asked, ARRAYSIZE(Asked) - 1, L"%s %s", State->AskAddress, State->AskValue);
    if (Asked[0] && wcscmp(Asked, Window->Asked)) /* a new question: be seen */
    {
        Window->Scroll = 0;
        Window->Focus = 1;
        if (GetForegroundWindow() != Window->hWnd)
        {
            FLASHWINFO Flash = { sizeof(Flash), Window->hWnd, FLASHW_ALL | FLASHW_TIMERNOFG, 0, 0 };
            FlashWindowEx(&Flash);
        }
    }
    wcscpy(Window->Asked, Asked);
    Fit(Window);
}

static VOID
Do(WINDOW *Window, INT Index)
{
    const STATE *State = Window->State;
    const SPOT *Spot = &Window->Spots[Index];
    const GADGET *Gadget;
    WCHAR Code[32] = L"";
    PWSTR p;
    BOOL Forget = Window->Forget;

    if (Index < 0 || Index >= Window->Count || !State)
        return;
    Gadget = &State->Gadgets[Spot->Gadget];
    Window->Forget = FALSE;
    switch (Spot->What)
    {
        case DO_POWER:
            Say(L"power %s", State->Power ? L"off" : L"on");
            break;
        case DO_CHOOSE:
            wcscpy(Window->Chosen, Gadget->Address);
            break;
        case DO_PAIR:
            wcscpy(Window->Chosen, Gadget->Address);
            Say(L"pair %s %d", Gadget->Address, Gadget->Type);
            Window->Keys = FALSE; /* the rows move now, don't let the next Enter land on Forget */
            Window->Focus = 0;
            break;
        case DO_CONNECT:
            Say(L"connect %s %d", Gadget->Address, Gadget->Type);
            break;
        case DO_DISCONNECT:
            Say(L"disconnect %s %d", Gadget->Address, Gadget->Type);
            break;
        case DO_FORGET:
            if (Forget)
                Say(L"forget %s %d", Gadget->Address, Gadget->Type);
            Window->Forget = !Forget;
            break;
        case DO_MICROPHONE:
            Say(L"microphone %s %s %d", Gadget->Microphone > 1 ? L"off" : L"on", Gadget->Address, Gadget->Type);
            break;
        case DO_YES:
            if (State->Ask == ASK_TYPE)
            {
                GetWindowTextW(Window->hEdit, Code, ARRAYSIZE(Code));
                for (p = Code; *p; ++p)
                {
                    if (*p <= L' ') /* one word, please */
                        memmove(p, p + 1, (wcslen(p + 1) + 1) * sizeof(WCHAR)), --p;
                }
            }
            Say(L"answer yes %s", Code);
            break;
        case DO_NO:
            Say(L"answer no");
            break;
    }
    Fit(Window);
}

static INT
Under(WINDOW *Window, LPARAM lParam)
{
    POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    INT i;

    for (i = Window->Count - 1; i >= 0; --i) /* the buttons come after the row they are on */
    {
        if (PtInRect(&Window->Spots[i].rc, pt))
            return i;
    }
    return -1;
}

static VOID
Move(WINDOW *Window, INT Step)
{
    const RECT *Spot;
    RECT rc;

    if (!Window->Count)
        return;
    Window->Focus = Window->Keys ? (Window->Focus + Step + Window->Count) % Window->Count : min(Window->Focus, Window->Count - 1);
    Window->Keys = TRUE;
    SetFocus(Window->hWnd);
    GetClientRect(Window->hWnd, &rc);
    Spot = &Window->Spots[Window->Focus].rc;
    if (Spot->top < 0)
        ScrollTo(Window, Window->Scroll + Spot->top - S(30));
    else if (Spot->bottom > rc.bottom)
        ScrollTo(Window, Window->Scroll + Spot->bottom - rc.bottom + S(10));
    InvalidateRect(Window->hWnd, NULL, FALSE);
}

static BOOL
Key(WINDOW *Window, WPARAM Code)
{
    BOOL Typing = GetFocus() == Window->hEdit;
    INT i, Yes = -1, No = -1;

    for (i = 0; i < Window->Count; ++i)
    {
        if (Window->Spots[i].What == DO_YES) Yes = i;
        if (Window->Spots[i].What == DO_NO) No = i;
    }
    switch (Code)
    {
        case VK_TAB:
            Move(Window, GetKeyState(VK_SHIFT) < 0 ? -1 : 1);
            return TRUE;
        case VK_DOWN:
        case VK_UP:
            if (Typing)
                return FALSE;
            Move(Window, Code == VK_DOWN ? 1 : -1);
            return TRUE;
        case VK_RETURN:
            if (Yes >= 0 && (Typing || !Window->Keys) && Window->State->Ask != ASK_CONFIRM)
                Do(Window, Yes);
            else if (Window->Keys)
                Do(Window, Window->Focus);
            return TRUE;
        case VK_SPACE:
            if (Typing || !Window->Keys)
                return FALSE;
            Do(Window, Window->Focus);
            return TRUE;
        case VK_ESCAPE:
            if (No >= 0)
                Do(Window, No);
            else
                PostMessageW(Window->hWnd, WM_CLOSE, 0, 0);
            return TRUE;
    }
    return FALSE;
}

static VOID
Paint(WINDOW *Window)
{
    PAINTSTRUCT ps;
    RECT rc;
    HDC hdc = BeginPaint(Window->hWnd, &ps), hdcMem;
    HBITMAP hBitmap;
    HGDIOBJ hOld;

    GetClientRect(Window->hWnd, &rc);
    hdcMem = CreateCompatibleDC(hdc);
    hBitmap = CreateCompatibleBitmap(hdc, max(1, rc.right), max(1, rc.bottom));
    hOld = SelectObject(hdcMem, hBitmap);
    FillRect(hdcMem, &rc, Window->Ui.FaceBrush);
    Walk(Window, hdcMem);
    BitBlt(hdc, 0, 0, rc.right, rc.bottom, hdcMem, 0, 0, SRCCOPY);
    SelectObject(hdcMem, hOld);
    DeleteObject(hBitmap);
    DeleteDC(hdcMem);
    EndPaint(Window->hWnd, &ps);
}

static LRESULT CALLBACK
WindowProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    WINDOW *Window = (WINDOW *)GetWindowLongPtrW(hWnd, GWLP_USERDATA);
    INT i;

    if (Msg == WM_NCCREATE)
    {
        Window = ((CREATESTRUCTW *)lParam)->lpCreateParams;
        Window->hWnd = hWnd;
        SetWindowLongPtrW(hWnd, GWLP_USERDATA, (LONG_PTR)Window);
    }
    if (!Window)
        return DefWindowProcW(hWnd, Msg, wParam, lParam);

    switch (Msg)
    {
        case WM_CREATE:
            PawUi_Load(&Window->Ui, hWnd);
            Window->hEdit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL, 0, 0, 10, 10, hWnd, NULL, ((CREATESTRUCTW *)lParam)->hInstance, NULL);
            SendMessageW(Window->hEdit, WM_SETFONT, (WPARAM)Window->Ui.Bold, FALSE);
            SendMessageW(Window->hEdit, EM_LIMITTEXT, 16, 0);
            SetTimer(hWnd, TIMER_LOOK, 10000, NULL);
            Window->Line = calloc(1, sizeof(*Window->Line));
            if (Window->Line)
            {
                Window->Line->hWnd = hWnd;
                Window->Line->Users = 2;
                if (!Start(ListenThread, Window->Line))
                    HangUp(Window->Line);
            }
            Fit(Window);
            return 0;

        case WM_NEWS:
            News(Window, (STATE *)lParam);
            return 0;

        case WM_TIMER:
            Look(Window);
            return 0;

        case WM_THEMECHANGED:
        case WM_SYSCOLORCHANGE:
        case WM_SETTINGCHANGE:
            PawUi_Load(&Window->Ui, hWnd);
            SendMessageW(Window->hEdit, WM_SETFONT, (WPARAM)Window->Ui.Bold, TRUE);
            Fit(Window);
            break;

        case WM_SIZE:
            if (wParam != SIZE_MINIMIZED)
                Fit(Window);
            return 0;

        case WM_GETMINMAXINFO:
            if (Window->Ui.Dpi)
            {
                ((MINMAXINFO *)lParam)->ptMinTrackSize.x = S(420);
                ((MINMAXINFO *)lParam)->ptMinTrackSize.y = S(300);
            }
            return 0;

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT:
            Paint(Window);
            return 0;

        case WM_CTLCOLOREDIT:
            SetTextColor((HDC)wParam, GetSysColor(COLOR_WINDOWTEXT));
            SetBkColor((HDC)wParam, Window->Ui.Page);
            return (LRESULT)Window->Ui.PageBrush;

        case WM_MOUSEMOVE:
        case WM_MOUSELEAVE:
            i = -1;
            if (Msg == WM_MOUSEMOVE)
            {
                TRACKMOUSEEVENT Track = { sizeof(Track), TME_LEAVE, hWnd, 0 };
                TrackMouseEvent(&Track);
                i = Under(Window, lParam);
            }
            if (i != Window->Hot)
            {
                Window->Hot = i;
                InvalidateRect(hWnd, NULL, FALSE);
            }
            return 0;

        case WM_LBUTTONDOWN:
            Window->Keys = FALSE;
            i = Under(Window, lParam);
            if (i >= 0)
                Window->Focus = i;
            Do(Window, i);
            return 0;

        case WM_MOUSEWHEEL:
            ScrollTo(Window, Window->Scroll - GET_WHEEL_DELTA_WPARAM(wParam) * S(56) / WHEEL_DELTA);
            return 0;

        case WM_VSCROLL:
        {
            SCROLLINFO Info = { sizeof(Info), SIF_ALL };

            GetScrollInfo(hWnd, SB_VERT, &Info);
            switch (LOWORD(wParam))
            {
                case SB_LINEUP: Info.nPos -= S(28); break;
                case SB_LINEDOWN: Info.nPos += S(28); break;
                case SB_PAGEUP: Info.nPos -= Info.nPage; break;
                case SB_PAGEDOWN: Info.nPos += Info.nPage; break;
                case SB_THUMBTRACK: Info.nPos = Info.nTrackPos; break;
            }
            ScrollTo(Window, Info.nPos);
            return 0;
        }

        case WM_DESTROY:
            KillTimer(hWnd, TIMER_LOOK);
            Say(L"scan off");
            Say(L"open off");
            if (Window->Line)
            {
                InterlockedExchange(&Window->Line->Closing, TRUE);
                HangUp(Window->Line);
            }
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

/* Comes back when the window is closed */
VOID
ShowBluetoothWindow(HINSTANCE hInstance, HWND hwndParent)
{
    WNDCLASSW Class = { 0 };
    WINDOW *Window;
    HWND hWnd = FindWindowW(WINDOW_CLASS, NULL);
    RECT rc, rcWork = { 0 };
    PAWUI Ui = { 0 };
    MSG Msg;

    if (hWnd || g_Window)
    {
        if (IsIconic(hWnd))
            ShowWindow(hWnd, SW_RESTORE);
        SetForegroundWindow(hWnd);
        return;
    }
    Window = calloc(1, sizeof(*Window));
    if (!Window)
        return;
    g_Window = Window;
    Window->Hot = -1;

    Class.lpfnWndProc = WindowProc;
    Class.hInstance = hInstance;
    Class.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    Class.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_CPLICON));
    Class.lpszClassName = WINDOW_CLASS;
    RegisterClassW(&Class);

    PawUi_Load(&Ui, NULL);
    SetRect(&rc, 0, 0, PawUi_Scale(&Ui, 500), PawUi_Scale(&Ui, 480));
    PawUi_Free(&Ui);
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &rcWork, 0);
    hWnd = CreateWindowExW(0, WINDOW_CLASS, L"Bluetooth", WS_OVERLAPPEDWINDOW | WS_VSCROLL,
                           max(rcWork.left, (rcWork.left + rcWork.right - rc.right + rc.left) / 2),
                           max(rcWork.top, (rcWork.top + rcWork.bottom - rc.bottom + rc.top) / 2),
                           rc.right - rc.left, rc.bottom - rc.top, hwndParent, NULL, hInstance, Window);
    if (hWnd)
    {
        ShowWindow(hWnd, SW_SHOWNORMAL);
        SetForegroundWindow(hWnd);
        while (GetMessageW(&Msg, NULL, 0, 0) > 0)
        {
            if (Msg.message == WM_KEYDOWN && (Msg.hwnd == Window->hWnd || Msg.hwnd == Window->hEdit) && Key(Window, Msg.wParam))
                continue;
            TranslateMessage(&Msg);
            DispatchMessageW(&Msg);
        }
        PawUi_Free(&Window->Ui);
        free(Window->State);
    }
    free(Window);
    g_Window = NULL;
    UnregisterClassW(WINDOW_CLASS, hInstance);
}
