/*
 * PROJECT:     PawOS Emoji
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A small window with all emoji. Win+. opens it, a click types one
 *
 * The window never becomes the active one, so the program below keeps its caret and simply gets
 * the emoji as if it was typed. While the window is open it listens to the keyboard: letters
 * search, arrows and Enter choose, Esc closes. All other keys go where they always go.
 */

#include <stdarg.h>
#include <stdlib.h>
#include <wchar.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <winreg.h>
#include <strsafe.h>
#include <reactos/pawui.h>

#include "resource.h"

#define CLASS_NAME L"PawEmojiPanel"
#define REG_PATH   L"Software\\PawOS\\Emoji"

#define MAX_EMOJI  2100
#define MAX_TEXT   20       /* UTF-16 units of one emoji */
#define MAX_RECENT 40
#define GROUPS     9
#define TABS       (GROUPS + 1)     /* the first one: used last */

#define COLUMNS 9
#define CELL    40
#define MARGIN  10
#define TOP     (MARGIN + 30 + 8 + 34 + 26)     /* search field, tabs, the name of the group */
#define ROWS    7
#define BOTTOM  30
#define WIDTH   (2 * MARGIN + COLUMNS * CELL + 8)
#define HEIGHT  (TOP + ROWS * CELL + BOTTOM)

#define WM_APP_KEY (WM_APP + 1) /* wParam: virtual key, lParam: character */

typedef struct _EMOJI
{
    BYTE Group;
    PCWSTR Text, Tone, Name, Words; /* Tone: the same with the lightest skin, may be empty */
} EMOJI;

static HINSTANCE g_hInst;
static PAWUI g_Ui;
static HFONT g_hEmoji, g_hTab;
static HHOOK g_hHook;
static HWND g_hWnd, g_hTarget;

static EMOJI g_All[MAX_EMOJI];
static int g_cAll;
static int g_Shown[MAX_EMOJI], g_cShown;
static WCHAR g_Recent[MAX_RECENT][MAX_TEXT];
static int g_cRecent;
static int g_Tone;                  /* 0: yellow, 1 to 5 */

static int g_Tab, g_Sel, g_Scroll;  /* g_Scroll in rows */
static WCHAR g_Search[40];
static int g_HotTab = -1;
static BOOL g_HotTone;
static BOOL g_Down[256];            /* keys whose release is ours, too */

/* ---- The list ------------------------------------------------------------------------------ */

static PWSTR NextField(PWSTR *Pos, WCHAR End)
{
    PWSTR Start = *Pos, p = wcschr(Start, End);

    if (!p)
        return NULL;
    *p = 0;
    *Pos = p + 1;
    return Start;
}

static BOOL List_Load(void)
{
    HRSRC hRes = FindResourceW(g_hInst, MAKEINTRESOURCEW(IDR_EMOJI), (LPCWSTR)RT_RCDATA);
    HGLOBAL hData = hRes ? LoadResource(g_hInst, hRes) : NULL;
    DWORD cb = hRes ? SizeofResource(g_hInst, hRes) : 0;
    PWSTR Text = hData ? HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, cb + sizeof(WCHAR)) : NULL;
    PWSTR Group;
    EMOJI *Emoji;

    if (!Text)
        return FALSE;
    CopyMemory(Text, LockResource(hData), cb);
    while (g_cAll < MAX_EMOJI && *Text)
    {
        Emoji = &g_All[g_cAll];
        Group = NextField(&Text, '\t');
        if (!Group ||
            !(Emoji->Text = NextField(&Text, '\t')) || !(Emoji->Tone = NextField(&Text, '\t')) ||
            !(Emoji->Name = NextField(&Text, '\t')) || !(Emoji->Words = NextField(&Text, '\n')))
            break;
        Emoji->Group = (BYTE)min(max(_wtoi(Group), 0), GROUPS - 1);
        g_cAll++;
    }
    return g_cAll != 0;
}

/* In the chosen skin color. U+1F3FB to U+1F3FF are the colors from light to dark */
static void EmojiText(const EMOJI *Emoji, PWSTR Out)
{
    int i;

    StringCchCopyW(Out, MAX_TEXT, g_Tone && *Emoji->Tone ? Emoji->Tone : Emoji->Text);
    for (i = 0; g_Tone && Out[i] && Out[i + 1]; i++)
    {
        if (Out[i] == 0xD83C && Out[i + 1] == 0xDFFB)
            Out[i + 1] = (WCHAR)(0xDFFB + g_Tone - 1);
    }
}

/* How well does the word at the beginning of a name or of a search word fit? 0: not at all */
static int Match(const EMOJI *Emoji, PCWSTR Word, int cch)
{
    PCWSTR Texts[2] = { Emoji->Name, Emoji->Words }, p;
    int i, Best = 0;

    for (i = 0; i < 2; i++)
    {
        for (p = Texts[i]; *p; p++)
        {
            if ((p == Texts[i] || p[-1] == ' ' || p[-1] == '-' || p[-1] == ':') && !_wcsnicmp(p, Word, cch))
            {
                int Points = (i ? 1 : 3) + ((!p[cch] || p[cch] == ' ' || p[cch] == ':') ? 2 : 0) +
                             (p == Emoji->Name ? 1 : 0);
                Best = max(Best, Points);
            }
        }
    }
    return Best;
}

static int Score(const EMOJI *Emoji)
{
    PCWSTR p = g_Search;
    int Sum = 0, n;

    while (*p)
    {
        while (*p == ' ')
            p++;
        for (n = 0; p[n] && p[n] != ' '; n++);
        if (!n)
            break;
        int Points = Match(Emoji, p, n);
        if (!Points)
            return 0;
        Sum += Points;
        p += n;
    }
    return Sum;
}

static int FindEmoji(PCWSTR Text)
{
    WCHAR Mine[MAX_TEXT];
    int i, Tone = g_Tone;

    for (i = 0; i < g_cAll; i++)
    {
        g_Tone = 0;
        EmojiText(&g_All[i], Mine);
        g_Tone = Tone;
        if (!wcscmp(Mine, Text))
            return i;
    }
    return -1;
}

static void Fill(void)
{
    int i, k, Points;

    g_cShown = 0;
    if (g_Search[0])
    {
        /* the best ones first: at most 6 points for one word, so a few rounds are enough */
        static BYTE Scores[MAX_EMOJI];
        int Best = 0;
        for (i = 0; i < g_cAll; i++)
        {
            Points = min(Score(&g_All[i]), 255);
            Scores[i] = (BYTE)Points;
            Best = max(Best, Points);
        }
        for (k = Best; k > 0; k--)
        {
            for (i = 0; i < g_cAll; i++)
            {
                if (Scores[i] == k)
                    g_Shown[g_cShown++] = i;
            }
        }
    }
    else if (!g_Tab)
    {
        for (i = 0; i < g_cRecent; i++)
        {
            k = FindEmoji(g_Recent[i]);
            if (k >= 0)
                g_Shown[g_cShown++] = k;
        }
    }
    else
    {
        for (i = 0; i < g_cAll; i++)
        {
            if (g_All[i].Group == g_Tab - 1)
                g_Shown[g_cShown++] = i;
        }
    }
    g_Sel = 0;
    g_Scroll = 0;
    if (g_hWnd)
        InvalidateRect(g_hWnd, NULL, FALSE);
}

/* ---- What is remembered: the last ones, the skin color ------------------------------------- */

static void Settings_Load(void)
{
    WCHAR Text[MAX_RECENT * MAX_TEXT];
    DWORD cb = sizeof(Text) - 2 * sizeof(WCHAR), Type, Tone;
    PWSTR p;
    HKEY hKey;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, REG_PATH, 0, KEY_READ, &hKey))
        return;
    if (!RegQueryValueExW(hKey, L"Recent", NULL, &Type, (BYTE *)Text, &cb) && Type == REG_MULTI_SZ)
    {
        Text[cb / sizeof(WCHAR)] = Text[cb / sizeof(WCHAR) + 1] = 0;
        for (p = Text; *p && g_cRecent < MAX_RECENT; p += wcslen(p) + 1)
            StringCchCopyW(g_Recent[g_cRecent++], MAX_TEXT, p);
    }
    cb = sizeof(Tone);
    if (!RegQueryValueExW(hKey, L"SkinTone", NULL, &Type, (BYTE *)&Tone, &cb) && Type == REG_DWORD && Tone <= 5)
        g_Tone = Tone;
    RegCloseKey(hKey);
}

static void Settings_Save(void)
{
    WCHAR Text[MAX_RECENT * MAX_TEXT + 1];
    DWORD Tone = g_Tone;
    HKEY hKey;
    int i, n = 0;

    if (RegCreateKeyExW(HKEY_CURRENT_USER, REG_PATH, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL))
        return;
    for (i = 0; i < g_cRecent; i++)
    {
        StringCchCopyW(Text + n, MAX_TEXT, g_Recent[i]);
        n += (int)wcslen(g_Recent[i]) + 1;
    }
    Text[n++] = 0;
    RegSetValueExW(hKey, L"Recent", 0, REG_MULTI_SZ, (BYTE *)Text, n * sizeof(WCHAR));
    RegSetValueExW(hKey, L"SkinTone", 0, REG_DWORD, (BYTE *)&Tone, sizeof(Tone));
    RegCloseKey(hKey);
}

static void Remember(const EMOJI *Emoji)
{
    int i;

    for (i = 0; i < g_cRecent && wcscmp(g_Recent[i], Emoji->Text); i++);
    if (i == g_cRecent && g_cRecent < MAX_RECENT)
        g_cRecent++;
    if (i == MAX_RECENT)
        i--;
    MoveMemory(g_Recent[1], g_Recent[0], i * sizeof(g_Recent[0]));
    StringCchCopyW(g_Recent[0], MAX_TEXT, Emoji->Text);
    Settings_Save();
}

/* ---- Typing it ----------------------------------------------------------------------------- */

static void Pick(int i)
{
    WCHAR Text[MAX_TEXT];
    INPUT Input[2 * MAX_TEXT];
    int n, c = 0;

    if (i < 0 || i >= g_cShown)
        return;
    EmojiText(&g_All[g_Shown[i]], Text);
    ZeroMemory(Input, sizeof(Input));
    for (n = 0; Text[n]; n++)
    {
        Input[c].type = INPUT_KEYBOARD;
        Input[c].ki.wScan = Text[n];
        Input[c++].ki.dwFlags = KEYEVENTF_UNICODE;
        Input[c] = Input[c - 1];
        Input[c++].ki.dwFlags |= KEYEVENTF_KEYUP;
    }
    SendInput(c, Input, sizeof(INPUT));
    Remember(&g_All[g_Shown[i]]);
}

/* ---- The window ---------------------------------------------------------------------------- */

static RECT Box(int Left, int Top, int Right, int Bottom)
{
    RECT rc;
    SetRect(&rc, PawUi_Scale(&g_Ui, Left), PawUi_Scale(&g_Ui, Top), PawUi_Scale(&g_Ui, Right),
            PawUi_Scale(&g_Ui, Bottom));
    return rc;
}

static RECT TabBox(int i)
{
    int x = MARGIN + i * (WIDTH - 2 * MARGIN) / TABS, y = MARGIN + 30 + 8;
    return Box(x, y, MARGIN + (i + 1) * (WIDTH - 2 * MARGIN) / TABS, y + 34);
}

static RECT ToneBox(void)
{
    return Box(WIDTH - MARGIN - 34, MARGIN, WIDTH - MARGIN, MARGIN + 30);
}

static int CellAt(int x, int y)
{
    int Cell = PawUi_Scale(&g_Ui, CELL), Column, Row, i;

    x -= PawUi_Scale(&g_Ui, MARGIN);
    y -= PawUi_Scale(&g_Ui, TOP);
    if (x < 0 || y < 0 || !Cell)
        return -1;
    Column = x / Cell;
    Row = y / Cell;
    if (Column >= COLUMNS || Row >= ROWS)
        return -1;
    i = (g_Scroll + Row) * COLUMNS + Column;
    return i < g_cShown ? i : -1;
}

static int MaxScroll(void)
{
    return max((g_cShown + COLUMNS - 1) / COLUMNS - ROWS, 0);
}

static void DrawEmoji(HDC hdc, HFONT hFont, PCWSTR Text, const RECT *rc)
{
    SIZE Size;
    HGDIOBJ hOld = SelectObject(hdc, hFont);

    GetTextExtentPoint32W(hdc, Text, (int)wcslen(Text), &Size);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, g_Ui.Text);
    TextOutW(hdc, (rc->left + rc->right - Size.cx) / 2, (rc->top + rc->bottom - Size.cy) / 2, Text, (int)wcslen(Text));
    SelectObject(hdc, hOld);
}

static void Paint(HDC hdc, const RECT *Client)
{
    /* clock, grinning face, waving hand, dog, burger, car, football, light bulb, heart, flag */
    static const PCWSTR Tabs[TABS] =
    {
        L"\xD83D\xDD52", L"\xD83D\xDE00", L"\xD83D\xDC4B", L"\xD83D\xDC36", L"\xD83C\xDF54", L"\xD83D\xDE97",
        L"\x26BD", L"\xD83D\xDCA1", L"\x2764\xFE0F", L"\xD83C\xDFC1"
    };
    WCHAR Text[128];
    RECT rc;
    int i, Row;

    FillRect(hdc, Client, g_Ui.FaceBrush);

    /* The search field: always ready, so it has a caret of its own */
    rc = Box(MARGIN, MARGIN, WIDTH - MARGIN - 34 - 6, MARGIN + 30);
    PawUi_RoundRect(hdc, &rc, PawUi_Scale(&g_Ui, 6), g_Ui.Page, g_Ui.Page, 256, g_Ui.Line, 256);
    InflateRect(&rc, -PawUi_Scale(&g_Ui, 10), 0);
    if (g_Search[0])
    {
        StringCchPrintfW(Text, _countof(Text), L"%s|", g_Search);
        PawUi_Text(&g_Ui, hdc, g_Ui.Font, g_Ui.Text, Text, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    else
    {
        LoadStringW(g_hInst, IDS_SEARCH, Text, _countof(Text));
        PawUi_Text(&g_Ui, hdc, g_Ui.Font, g_Ui.Dim, Text, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }

    rc = ToneBox();
    PawUi_Row(&g_Ui, hdc, &rc, g_HotTone ? PAWUI_HOT : 0);
    StringCchCopyW(Text, _countof(Text), L"\x270B"); /* a hand */
    if (g_Tone)
    {
        Text[1] = 0xD83C;
        Text[2] = (WCHAR)(0xDFFB + g_Tone - 1);
        Text[3] = 0;
    }
    DrawEmoji(hdc, g_hTab, Text, &rc);

    for (i = 0; i < TABS; i++)
    {
        rc = TabBox(i);
        PawUi_Row(&g_Ui, hdc, &rc, (i == g_Tab && !g_Search[0] ? PAWUI_CHOSEN : 0) | (i == g_HotTab ? PAWUI_HOT : 0));
        DrawEmoji(hdc, g_hTab, Tabs[i], &rc);
    }

    if (!g_Search[0])
    {
        rc = Box(MARGIN, TOP - 22, WIDTH - MARGIN, TOP - 2);
        LoadStringW(g_hInst, g_Tab ? IDS_GROUP + g_Tab - 1 : IDS_RECENT, Text, _countof(Text));
        PawUi_Heading(&g_Ui, hdc, &rc, Text);
    }

    for (Row = 0; Row < ROWS; Row++)
    {
        for (i = 0; i < COLUMNS; i++)
        {
            int Item = (g_Scroll + Row) * COLUMNS + i;
            if (Item >= g_cShown)
                break;
            rc = Box(MARGIN + i * CELL, TOP + Row * CELL, MARGIN + (i + 1) * CELL, TOP + (Row + 1) * CELL);
            if (Item == g_Sel)
                PawUi_Row(&g_Ui, hdc, &rc, PAWUI_CHOSEN);
            EmojiText(&g_All[g_Shown[Item]], Text);
            DrawEmoji(hdc, g_hEmoji, Text, &rc);
        }
    }
    if (!g_cShown)
    {
        rc = Box(MARGIN, TOP + 40, WIDTH - MARGIN, TOP + 80);
        LoadStringW(g_hInst, g_Search[0] ? IDS_NOTHING : IDS_NORECENT, Text, _countof(Text));
        PawUi_Text(&g_Ui, hdc, g_Ui.Font, g_Ui.Dim, Text, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    if (MaxScroll())
    {
        /* a slim bar that shows how far down this is */
        int Track = PawUi_Scale(&g_Ui, ROWS * CELL), All = MaxScroll() + ROWS;
        int Length = max(Track * ROWS / All, PawUi_Scale(&g_Ui, 24));
        rc = Box(WIDTH - 7, TOP, WIDTH - 3, TOP);
        rc.top += (Track - Length) * g_Scroll / MaxScroll();
        rc.bottom = rc.top + Length;
        PawUi_RoundRect(hdc, &rc, PawUi_Scale(&g_Ui, 2), g_Ui.Dim, g_Ui.Dim, 160, g_Ui.Dim, 0);
    }

    rc = Box(MARGIN, HEIGHT - BOTTOM, WIDTH - MARGIN, HEIGHT);
    Text[0] = 0;
    if (g_HotTone)
        LoadStringW(g_hInst, IDS_TONE, Text, _countof(Text));
    else if (g_Sel < g_cShown)
        StringCchCopyW(Text, _countof(Text), g_All[g_Shown[g_Sel]].Name);
    PawUi_Text(&g_Ui, hdc, g_Ui.Font, g_Ui.Dim, Text, &rc,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);

    {
        HBRUSH hLine = CreateSolidBrush(g_Ui.Line);
        FrameRect(hdc, Client, hLine);
        DeleteObject(hLine);
    }
}

static void OnPaint(HWND hWnd)
{
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hWnd, &ps), hdcMem = CreateCompatibleDC(hdc);
    HBITMAP hbm;
    HGDIOBJ hOld;
    RECT rc;

    GetClientRect(hWnd, &rc);
    hbm = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
    hOld = SelectObject(hdcMem, hbm);
    Paint(hdcMem, &rc);
    BitBlt(hdc, 0, 0, rc.right, rc.bottom, hdcMem, 0, 0, SRCCOPY);
    SelectObject(hdcMem, hOld);
    DeleteObject(hbm);
    DeleteDC(hdcMem);
    EndPaint(hWnd, &ps);
}

static void Look_Load(HWND hWnd)
{
    LOGFONTW lf = { 0 };

    PawUi_Load(&g_Ui, hWnd);
    if (g_hEmoji)
        DeleteObject(g_hEmoji);
    if (g_hTab)
        DeleteObject(g_hTab);
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfHeight = -PawUi_Scale(&g_Ui, 24);
    StringCchCopyW(lf.lfFaceName, _countof(lf.lfFaceName), L"Paw Emoji");
    g_hEmoji = CreateFontIndirectW(&lf);
    lf.lfHeight = -PawUi_Scale(&g_Ui, 18);
    g_hTab = CreateFontIndirectW(&lf);
}

/* Under the caret of the program, or in the middle at the bottom */
static void Place(HWND hWnd)
{
    GUITHREADINFO Info = { sizeof(Info) };
    MONITORINFO Monitor = { sizeof(Monitor) };
    int cx = PawUi_Scale(&g_Ui, WIDTH), cy = PawUi_Scale(&g_Ui, HEIGHT), x, y;
    RECT rc;

    GetMonitorInfoW(MonitorFromWindow(g_hTarget, MONITOR_DEFAULTTOPRIMARY), &Monitor);
    x = (Monitor.rcWork.left + Monitor.rcWork.right - cx) / 2;
    y = Monitor.rcWork.bottom - cy - PawUi_Scale(&g_Ui, 12);
    if (g_hTarget && GetGUIThreadInfo(GetWindowThreadProcessId(g_hTarget, NULL), &Info) && Info.hwndCaret)
    {
        rc = Info.rcCaret;
        MapWindowPoints(Info.hwndCaret, NULL, (POINT *)&rc, 2);
        x = rc.left;
        y = rc.bottom + PawUi_Scale(&g_Ui, 6);
        if (y + cy > Monitor.rcWork.bottom)
            y = rc.top - PawUi_Scale(&g_Ui, 6) - cy;
    }
    x = max(min(x, Monitor.rcWork.right - cx), Monitor.rcWork.left);
    y = max(min(y, Monitor.rcWork.bottom - cy), Monitor.rcWork.top);
    SetWindowPos(hWnd, HWND_TOPMOST, x, y, cx, cy, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

static void Select(int i)
{
    if (!g_cShown)
        return;
    g_Sel = min(max(i, 0), g_cShown - 1);
    if (g_Sel / COLUMNS < g_Scroll)
        g_Scroll = g_Sel / COLUMNS;
    if (g_Sel / COLUMNS >= g_Scroll + ROWS)
        g_Scroll = g_Sel / COLUMNS - ROWS + 1;
    InvalidateRect(g_hWnd, NULL, FALSE);
}

static void OnKey(UINT vk, WCHAR ch)
{
    int n = (int)wcslen(g_Search);

    switch (vk)
    {
        case VK_ESCAPE:
            if (!n)
            {
                DestroyWindow(g_hWnd);
                return;
            }
            g_Search[0] = 0;
            Fill();
            return;
        case VK_RETURN: Pick(g_Sel); return;
        case VK_LEFT:   Select(g_Sel - 1); return;
        case VK_RIGHT:  Select(g_Sel + 1); return;
        case VK_UP:     Select(g_Sel - COLUMNS >= 0 ? g_Sel - COLUMNS : g_Sel); return;
        case VK_DOWN:   Select(g_Sel + COLUMNS); return;
        case VK_PRIOR:  Select(g_Sel - ROWS * COLUMNS); return;
        case VK_NEXT:   Select(g_Sel + ROWS * COLUMNS); return;
        case VK_HOME:   Select(0); return;
        case VK_END:    Select(g_cShown - 1); return;
        case VK_TAB:
            g_Search[0] = 0;
            g_Tab = (g_Tab + (GetKeyState(VK_SHIFT) < 0 ? TABS - 1 : 1)) % TABS;
            Fill();
            return;
        case VK_BACK:
            if (n)
                g_Search[n - 1] = 0;
            Fill();
            return;
    }
    if (ch >= ' ' && n < (int)_countof(g_Search) - 1)
    {
        g_Search[n] = ch;
        g_Search[n + 1] = 0;
        Fill();
    }
}

/* Every key on its way to a program passes here. Be quick: only look, the work is posted */
static LRESULT CALLBACK KeyHook(int Code, WPARAM wParam, LPARAM lParam)
{
    KBDLLHOOKSTRUCT *Key = (KBDLLHOOKSTRUCT *)lParam;
    BYTE Keys[256] = { 0 };
    WCHAR Text[4] = { 0 };
    UINT vk;
    BOOL Mine = FALSE;

    if (Code != HC_ACTION || (Key->flags & LLKHF_INJECTED) || (Key->vkCode & ~0xFF))
        return CallNextHookEx(g_hHook, Code, wParam, lParam);
    vk = Key->vkCode;
    if (wParam == WM_KEYUP || wParam == WM_SYSKEYUP)
    {
        if (g_Down[vk])
        {
            g_Down[vk] = FALSE;
            return 1;
        }
        return CallNextHookEx(g_hHook, Code, wParam, lParam);
    }
    if (GetAsyncKeyState(VK_CONTROL) < 0 || GetAsyncKeyState(VK_MENU) < 0 || GetAsyncKeyState(VK_LWIN) < 0 ||
        GetAsyncKeyState(VK_RWIN) < 0)
        return CallNextHookEx(g_hHook, Code, wParam, lParam);

    switch (vk)
    {
        case VK_ESCAPE: case VK_RETURN: case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN:
        case VK_PRIOR: case VK_NEXT: case VK_HOME: case VK_END: case VK_TAB:
            Mine = TRUE;
            break;
        case VK_BACK:
        case VK_SPACE:
            /* without a word to search for they belong to the program */
            Mine = g_Search[0] != 0;
            Text[0] = vk == VK_SPACE ? ' ' : 0;
            break;
        case VK_PACKET: case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT: case VK_CAPITAL:
            break;
        default:
            if (GetAsyncKeyState(VK_SHIFT) < 0)
                Keys[VK_SHIFT] = 0x80;
            if (ToUnicodeEx(vk, Key->scanCode, Keys, Text, _countof(Text), 0,
                            GetKeyboardLayout(GetWindowThreadProcessId(GetForegroundWindow(), NULL))) == 1 &&
                Text[0] > ' ')
                Mine = TRUE;
    }
    if (!Mine)
        return CallNextHookEx(g_hHook, Code, wParam, lParam);
    g_Down[vk] = TRUE;
    PostMessageW(g_hWnd, WM_APP_KEY, vk, Text[0]);
    return 1;
}

static LRESULT CALLBACK WndProc(HWND hWnd, UINT Message, WPARAM wParam, LPARAM lParam)
{
    POINT pt = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
    RECT rc;
    int i;

    switch (Message)
    {
        case WM_CREATE:
            g_hWnd = hWnd;
            Look_Load(hWnd);
            SetTimer(hWnd, 1, 250, NULL);
            return 0;

        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_ERASEBKGND:
            return TRUE;
        case WM_PAINT:
            OnPaint(hWnd);
            return 0;

        case WM_APP_KEY:
            OnKey((UINT)wParam, (WCHAR)lParam);
            return 0;

        case WM_MOUSEMOVE:
        {
            TRACKMOUSEEVENT Track = { sizeof(Track), TME_LEAVE, hWnd, 0 };
            int Tab = -1, Cell = CellAt(pt.x, pt.y);
            BOOL Tone;

            for (i = 0; i < TABS; i++)
            {
                rc = TabBox(i);
                if (PtInRect(&rc, pt))
                    Tab = i;
            }
            rc = ToneBox();
            Tone = PtInRect(&rc, pt);
            if (Tab != g_HotTab || Tone != g_HotTone || (Cell >= 0 && Cell != g_Sel))
            {
                g_HotTab = Tab;
                g_HotTone = Tone;
                if (Cell >= 0)
                    g_Sel = Cell;
                InvalidateRect(hWnd, NULL, FALSE);
            }
            TrackMouseEvent(&Track);
            return 0;
        }
        case WM_MOUSELEAVE:
            g_HotTab = -1;
            g_HotTone = FALSE;
            InvalidateRect(hWnd, NULL, FALSE);
            return 0;

        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
            rc = ToneBox();
            if (PtInRect(&rc, pt))
            {
                g_Tone = (g_Tone + 1) % 6;
                Settings_Save();
                InvalidateRect(hWnd, NULL, FALSE);
                return 0;
            }
            for (i = 0; i < TABS; i++)
            {
                rc = TabBox(i);
                if (PtInRect(&rc, pt))
                {
                    g_Tab = i;
                    g_Search[0] = 0;
                    Fill();
                    return 0;
                }
            }
            i = CellAt(pt.x, pt.y);
            if (i >= 0)
                Pick(i);
            return 0;

        case WM_MOUSEWHEEL:
            g_Scroll = min(max(g_Scroll - (short)HIWORD(wParam) / WHEEL_DELTA * 2, 0), MaxScroll());
            GetCursorPos(&pt);
            ScreenToClient(hWnd, &pt);
            i = CellAt(pt.x, pt.y);
            if (i >= 0)
                g_Sel = i;
            InvalidateRect(hWnd, NULL, FALSE);
            return 0;

        case WM_TIMER:
            /* Another program in front: the panel belongs to the one that it was opened for */
            if (GetForegroundWindow() != g_hTarget && GetForegroundWindow())
                DestroyWindow(hWnd);
            return 0;

        case WM_THEMECHANGED:
        case WM_SYSCOLORCHANGE:
        case WM_SETTINGCHANGE:
            Look_Load(hWnd);
            GetWindowRect(hWnd, &rc);
            SetWindowPos(hWnd, NULL, 0, 0, PawUi_Scale(&g_Ui, WIDTH), PawUi_Scale(&g_Ui, HEIGHT),
                         SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            InvalidateRect(hWnd, NULL, FALSE);
            break;

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hWnd, Message, wParam, lParam);
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hPrev, LPWSTR CmdLine, int nShow)
{
    WNDCLASSEXW wc = { sizeof(wc) };
    WCHAR Title[64];
    HWND hOld;
    MSG Msg;

    g_hInst = hInstance;

    /* Win+. a second time closes it again */
    hOld = FindWindowW(CLASS_NAME, NULL);
    if (hOld)
    {
        PostMessageW(hOld, WM_CLOSE, 0, 0);
        return 0;
    }
    g_hTarget = GetForegroundWindow();

    if (!List_Load())
        return 1;
    Settings_Load();
    g_Tab = g_cRecent ? 0 : 1;
    Fill();

    wc.style = CS_DROPSHADOW | CS_DBLCLKS;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = CLASS_NAME;
    RegisterClassExW(&wc);
    LoadStringW(hInstance, IDS_TITLE, Title, _countof(Title));
    if (!CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, CLASS_NAME, Title, WS_POPUP,
                         0, 0, 0, 0, NULL, NULL, hInstance, NULL))
        return 1;
    Place(g_hWnd);
    g_hHook = SetWindowsHookExW(WH_KEYBOARD_LL, KeyHook, hInstance, 0);

    while (GetMessageW(&Msg, NULL, 0, 0) > 0)
    {
        TranslateMessage(&Msg);
        DispatchMessageW(&Msg);
    }
    if (g_hHook)
        UnhookWindowsHookEx(g_hHook);
    PawUi_Free(&g_Ui);
    return 0;
}
