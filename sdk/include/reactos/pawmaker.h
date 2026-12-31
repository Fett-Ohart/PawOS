/*
 * PROJECT:     PawOS print system
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     How others use makerprn.exe, the program that deals with the drivers of printers' makers
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 */

#ifndef _PAWMAKER_H_
#define _PAWMAKER_H_

#include <pawprint.h>

/* How it ended */
#define MAKER_OK                0
#define MAKER_FAILED            1
#define MAKER_USAGE             2
#define MAKER_SAME              3   /* The settings window was closed without a change */
#define MAKER_NEEDS_WINDOWS     4   /* The driver is only an addition to parts that Microsoft keeps to itself */
#define MAKER_NOT_CONNECTED     5   /* No such printer on the cable. If there was only one driver, it is installed for later */

#ifdef PAWMAKER_RUN
/**
 * Runs it, without freezing the window of whoever waits.
 * @param hWnd is locked for so long, and gets the focus back. May be NULL
 * @return MAKER_*
 */
static inline DWORD
RunMaker(HWND hWnd, PCWSTR pwszArguments)
{
    BOOL bWow = FALSE;
    DWORD dwCode = MAKER_FAILED, dwWait;
    MSG Msg;
    PROCESS_INFORMATION Process;
    PWSTR pwszCommand;
    STARTUPINFOW Startup;
    SIZE_T cch = MAX_PATH + 32 + wcslen(pwszArguments);

    pwszCommand = (PWSTR)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, cch * sizeof(WCHAR));
    if (!pwszCommand)
        return MAKER_FAILED;

    /* There is only one for 64 bits, like the drivers */
    pwszCommand[0] = L'"';
    if (IsWow64Process(GetCurrentProcess(), &bWow) && bWow)
    {
        GetWindowsDirectoryW(pwszCommand + 1, MAX_PATH);
        wcscat(pwszCommand, L"\\Sysnative");
    }
    else
    {
        GetSystemDirectoryW(pwszCommand + 1, MAX_PATH);
    }
    wcscat(pwszCommand, L"\\makerprn.exe\" ");
    wcscat(pwszCommand, pwszArguments);

    ZeroMemory(&Startup, sizeof(Startup));
    Startup.cb = sizeof(Startup);
    if (!CreateProcessW(NULL, pwszCommand, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &Startup, &Process))
    {
        HeapFree(GetProcessHeap(), 0, pwszCommand);
        return MAKER_FAILED;
    }
    HeapFree(GetProcessHeap(), 0, pwszCommand);
    AllowSetForegroundWindow(Process.dwProcessId);

    if (hWnd)
        EnableWindow(hWnd, FALSE);
    do
    {
        dwWait = MsgWaitForMultipleObjects(1, &Process.hProcess, FALSE, INFINITE, QS_ALLINPUT);
        while (dwWait == WAIT_OBJECT_0 + 1 && PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
        {
            if (Msg.message == WM_QUIT)
            {
                PostQuitMessage((int)Msg.wParam);
                dwWait = WAIT_OBJECT_0;
                break;
            }
            TranslateMessage(&Msg);
            DispatchMessageW(&Msg);
        }
    }
    while (dwWait == WAIT_OBJECT_0 + 1);
    GetExitCodeProcess(Process.hProcess, &dwCode);
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
    if (hWnd)
    {
        EnableWindow(hWnd, TRUE);
        SetForegroundWindow(hWnd);
    }
    return dwCode;
}
#endif /* PAWMAKER_RUN */

#endif /* _PAWMAKER_H_ */
