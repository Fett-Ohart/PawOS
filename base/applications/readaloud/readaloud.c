/*
 * PROJECT:     PawOS Read Aloud
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later), as eSpeak NG
 * PURPOSE:     The window with the few settings, and the clockwork
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "readaloud.h"

#define SETTINGS_KEY    L"Software\\Rune Paw\\Read Aloud"
#define RUN_KEY         L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define RUN_NAME        L"Read Aloud"
#define LOOK_TIMER      1
#define LOOK_EVERY      120 /* ms */

HINSTANCE g_hInstance;
BOOL g_Pointer = TRUE;
BOOL g_Letters = TRUE;
static INT s_Speed = 40;

static DWORD
LoadSetting(PCWSTR Name, DWORD Default)
{
    DWORD Value, Size = sizeof(Value), Type;

    if (SHGetValueW(HKEY_CURRENT_USER, SETTINGS_KEY, Name, &Type, &Value, &Size) != ERROR_SUCCESS ||
        Type != REG_DWORD)
    {
        return Default;
    }
    return Value;
}

static VOID
SaveSetting(PCWSTR Name, DWORD Value)
{
    SHSetValueW(HKEY_CURRENT_USER, SETTINGS_KEY, Name, REG_DWORD, &Value, sizeof(Value));
}

static VOID
SetAutostart(BOOL On)
{
    WCHAR Path[MAX_PATH + 16], Program[MAX_PATH];

    if (!On)
    {
        SHDeleteValueW(HKEY_CURRENT_USER, RUN_KEY, RUN_NAME);
        return;
    }
    GetModuleFileNameW(NULL, Program, ARRAYSIZE(Program));
    StringCchPrintfW(Path, ARRAYSIZE(Path), L"\"%s\" /quiet", Program);
    SHSetValueW(HKEY_CURRENT_USER, RUN_KEY, RUN_NAME, REG_SZ, Path, (DWORD)(wcslen(Path) + 1) * sizeof(WCHAR));
}

static VOID
SayString(UINT Id)
{
    WCHAR Text[256];

    if (LoadStringW(g_hInstance, Id, Text, ARRAYSIZE(Text)))
        Say(Text, TRUE);
}

static INT_PTR CALLBACK
MainProc(HWND hDlg, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    switch (Msg)
    {
        case WM_INITDIALOG:
        {
            WCHAR Text[256];
            VOICE_STATE State;

            SendMessageW(hDlg, WM_SETICON, ICON_BIG, (LPARAM)LoadIconW(g_hInstance, MAKEINTRESOURCEW(IDI_MAIN)));
            if (!SendDlgItemMessageW(hDlg, IDC_PICTURE, STM_GETICON, 0, 0))
                DbgPrint("readaloud: no picture, error %lu\n", GetLastError());
            SendDlgItemMessageW(hDlg, IDC_PICTURE, STM_SETICON, (WPARAM)LoadIconW(g_hInstance, MAKEINTRESOURCEW(IDI_MAIN)), 0);
            SendDlgItemMessageW(hDlg, IDC_SPEED, TBM_SETRANGE, FALSE, MAKELPARAM(0, 100));
            SendDlgItemMessageW(hDlg, IDC_SPEED, TBM_SETPAGESIZE, 0, 10);
            SendDlgItemMessageW(hDlg, IDC_SPEED, TBM_SETLINESIZE, 0, 5);
            SendDlgItemMessageW(hDlg, IDC_SPEED, TBM_SETPOS, TRUE, s_Speed);
            CheckDlgButton(hDlg, IDC_POINTER, g_Pointer);
            CheckDlgButton(hDlg, IDC_LETTERS, g_Letters);
            CheckDlgButton(hDlg, IDC_AUTOSTART,
                           SHGetValueW(HKEY_CURRENT_USER, RUN_KEY, RUN_NAME, NULL, NULL, NULL) == ERROR_SUCCESS);

            State = VoiceOpen();
            VoiceSpeed(s_Speed);
            if (State != VoiceReady)
            {
                /* Nobody would hear it, so at least show it */
                LoadStringW(g_hInstance, State == VoiceNoData ? IDS_NOVOICE : IDS_NOSOUND, Text, ARRAYSIZE(Text));
                SetDlgItemTextW(hDlg, IDC_NOVOICE, Text);
            }
            SayString(IDS_HELLO);
            SetTimer(hDlg, LOOK_TIMER, LOOK_EVERY, NULL);
            return TRUE;
        }

        case WM_TIMER:
            Look(hDlg);
            return TRUE;

        case WM_HSCROLL:
            s_Speed = (INT)SendDlgItemMessageW(hDlg, IDC_SPEED, TBM_GETPOS, 0, 0);
            VoiceSpeed(s_Speed);
            SaveSetting(L"Speed", s_Speed);
            return TRUE;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_POINTER:
                    g_Pointer = IsDlgButtonChecked(hDlg, IDC_POINTER) == BST_CHECKED;
                    SaveSetting(L"Pointer", g_Pointer);
                    return TRUE;
                case IDC_LETTERS:
                    g_Letters = IsDlgButtonChecked(hDlg, IDC_LETTERS) == BST_CHECKED;
                    SaveSetting(L"Letters", g_Letters);
                    return TRUE;
                case IDC_AUTOSTART:
                    SetAutostart(IsDlgButtonChecked(hDlg, IDC_AUTOSTART) == BST_CHECKED);
                    return TRUE;
                case IDC_TRY:
                    Look(hDlg); /* The button got the keyboard: that news comes first, not on top */
                    SayString(IDS_HELLO);
                    return TRUE;
                case IDCANCEL:
                    /* Escape must not turn the voice off by accident, only "Turn off" and the X do */
                    if ((HWND)lParam == GetDlgItem(hDlg, IDCANCEL))
                        DestroyWindow(hDlg);
                    return TRUE;
            }
            break;

        case WM_CLOSE:
            DestroyWindow(hDlg);
            return TRUE;

        case WM_DESTROY:
            KillTimer(hDlg, LOOK_TIMER);
            VoiceClose();
            PostQuitMessage(0);
            return TRUE;
    }
    return FALSE;
}

int WINAPI
wWinMain(HINSTANCE hInstance, HINSTANCE hPrevious, LPWSTR CommandLine, int Show)
{
    INITCOMMONCONTROLSEX Controls = { sizeof(Controls), ICC_WIN95_CLASSES };
    WCHAR Title[64];
    HANDLE hMutex;
    HWND hDlg;
    MSG Msg;

    UNREFERENCED_PARAMETER(hPrevious);
    UNREFERENCED_PARAMETER(Show);

    g_hInstance = hInstance;
    LoadStringW(hInstance, IDS_TITLE, Title, ARRAYSIZE(Title));

    /* One voice is enough: show the one that runs */
    hMutex = CreateMutexW(NULL, TRUE, L"PawReadAloud");
    if (hMutex && GetLastError() == ERROR_ALREADY_EXISTS)
    {
        hDlg = FindWindowW(NULL, Title);
        if (hDlg)
        {
            ShowWindow(hDlg, SW_RESTORE);
            SetForegroundWindow(hDlg);
        }
        return 0;
    }

    InitCommonControlsEx(&Controls);
    g_Pointer = LoadSetting(L"Pointer", TRUE) != 0;
    g_Letters = LoadSetting(L"Letters", TRUE) != 0;
    s_Speed = min(100, LoadSetting(L"Speed", 40));

    hDlg = CreateDialogParamW(hInstance, MAKEINTRESOURCEW(IDD_MAIN), NULL, MainProc, 0);
    if (!hDlg)
        return 1;
    ShowWindow(hDlg, StrStrIW(CommandLine, L"/quiet") ? SW_SHOWMINNOACTIVE : SW_SHOWNORMAL);

    while (GetMessageW(&Msg, NULL, 0, 0) > 0)
    {
        if (!IsDialogMessageW(hDlg, &Msg))
        {
            TranslateMessage(&Msg);
            DispatchMessageW(&Msg);
        }
    }
    return 0;
}
