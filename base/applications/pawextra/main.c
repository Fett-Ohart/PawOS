/*
 * PROJECT:     PawOS Optional Extras
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Start
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * pawextra             the window, also in the Control Panel
 * pawextra /add WORD   somebody clicked on "get it" in another program (WORD: pictures or video). Switches the extras on,
 *                      opens the window and starts
 * pawextra /about      only where the files are from and their licences, for Setup's page
 * pawextra /quiet      at every sign-in: gets what is wanted and still missing, without a window. Ends at once if that's nothing
 * pawextra /stick      from Setup, before it installs devices: takes this PC's Wi-Fi files from the install stick, if it
 *                      has some. No internet, no question: they came with the stick
 */

#include "pawextra.h"

static VOID Balloon(UINT Text)
{
    NOTIFYICONDATAW Icon = { sizeof(Icon) };

    Icon.hWnd = CreateWindowW(L"Static", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, NULL, NULL);
    Icon.uID = 1;
    Icon.uFlags = NIF_ICON | NIF_TIP | NIF_INFO;
    Icon.hIcon = LoadIconW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(IDI_MAIN));
    LoadStringW(NULL, IDS_NAME, Icon.szTip, _countof(Icon.szTip));
    LoadStringW(NULL, IDS_NAME, Icon.szInfoTitle, _countof(Icon.szInfoTitle));
    LoadStringW(NULL, Text, Icon.szInfo, _countof(Icon.szInfo));
    Icon.dwInfoFlags = NIIF_INFO;
    if (Shell_NotifyIconW(NIM_ADD, &Icon))
    {
        Sleep(15000);
        Shell_NotifyIconW(NIM_DELETE, &Icon);
    }
}

static INT Quiet(VOID)
{
    FETCH Fetch = { 0 };
    UINT Try;
    GOT Got;

    if (!Wanted_Get() || !IsUserAnAdmin() || !List_Load())
        return 0;
    /* One is enough. The window starts one, too, when it closes too early */
    CreateMutexW(NULL, FALSE, L"Global\\PawExtrasQuiet");
    if (GetLastError() == ERROR_ALREADY_EXISTS)
        return 0;
    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
    Sleep(20000);           /* the desktop goes first */

    /* A laptop may find its network late. After ten minutes ask only twice an hour, and no more after a day. */
    for (Try = 0; Try < 58; Try++)
    {
        Got = Fetch_Run(&Fetch);
        if (Got != GOT_OFFLINE)
            break;
        Sleep(Try < 10 ? 60000 : 1800000);
        if (!Wanted_Get())
            return 0;
    }
    if (Fetch.NewWifi)
        Balloon(IDS_RESTART);
    return 0;
}

static INT Stick(VOID)
{
    FETCH Fetch = { 0 };

    if (!List_Load())
        return 1;
    Fetch.Offline = TRUE;
    Fetch.OnlyWifi = TRUE;
    Fetch_Run(&Fetch);
    return 0;
}

int WINAPI wWinMain(HINSTANCE Instance, HINSTANCE Previous, LPWSTR Line, int Show)
{
    BOOL Start = wcsstr(Line, L"/add") != NULL;

    if (wcsstr(Line, L"/quiet"))
        return Quiet();
    if (wcsstr(Line, L"/stick"))
        return Stick();
    if (!List_Load())
        return 1;
    return Window_Run(Instance, Show, Start, wcsstr(Line, L"/about") != NULL);
}
