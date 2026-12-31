/*
 * PROJECT:     PawOS Remote Access windows
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Connecting
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "rasdlg.h"

#define WM_BEGIN (WM_APP + 1)

typedef struct
{
    PENTRYREF Entry;
    RASDIALPARAMSW Params;
    HRASCONN Link;
    DWORD Error;
    BOOL Done;
    UINT DialEvent;
} DIALING;

static void ShowDialing(HWND hDlg, DIALING *Me, BOOL Busy)
{
    WCHAR Text[512];

    ShowWindow(GetDlgItem(hDlg, IDC_PROGRESS), Busy ? SW_SHOW : SW_HIDE);
    SendDlgItemMessageW(hDlg, IDC_PROGRESS, PBM_SETMARQUEE, Busy, 40);
    ShowWindow(GetDlgItem(hDlg, IDOK), Busy ? SW_HIDE : SW_SHOW);
    if (Busy)
    {
        SetSaid(hDlg, IDC_TITLE, IDS_CONNECTING, Me->Entry->Name, NULL);
        SetDlgItemTextW(hDlg, IDC_TEXT, L"");
        SetFocus(GetDlgItem(hDlg, IDCANCEL));
        return;
    }
    SetSaid(hDlg, IDC_TITLE, IDS_FAILED, Me->Entry->Name, NULL);
    ErrorWords(Me->Error, Text, _countof(Text));
    SetDlgItemTextW(hDlg, IDC_TEXT, Text);
    SetSaid(hDlg, IDCANCEL, IDS_CLOSE, NULL, NULL);
    SendMessageW(hDlg, WM_NEXTDLGCTL, (WPARAM)GetDlgItem(hDlg, IDOK), TRUE);
}

static void Failed(HWND hDlg, DIALING *Me, DWORD Error)
{
    HRASCONN Link = Me->Link;

    Me->Link = NULL;
    Me->Error = Error;
    if (Link)
        RasHangUpW(Link);
    ShowDialing(hDlg, Me, FALSE);
}

static INT_PTR CALLBACK DialingProc(HWND hDlg, UINT Message, WPARAM wParam, LPARAM lParam)
{
    DIALING *Me = (DIALING *)GetWindowLongPtrW(hDlg, DWLP_USER);
    DWORD Error;

    if (Me && Message == Me->DialEvent && Me->DialEvent)
        Message = WM_RASDIALEVENT;
    switch (Message)
    {
        case WM_INITDIALOG:
            Me = (DIALING *)lParam;
            SetWindowLongPtrW(hDlg, DWLP_USER, lParam);
            Me->DialEvent = RegisterWindowMessageA(RASDIALEVENT);
            SetSaid(hDlg, 0, IDS_CONNECTTITLE, Me->Entry->Name, NULL);
            Bold(hDlg, IDC_TITLE);
            Place(hDlg, Me->Entry->hOwner);
            ShowDialing(hDlg, Me, TRUE);
            PostMessageW(hDlg, WM_BEGIN, 0, 0);
            return TRUE;

        case WM_BEGIN:
            /* The service may have to start first; so the window is painted before that */
            UpdateWindow(hDlg);
            Me->Link = NULL;
            Error = RasDialW(NULL, Me->Entry->Phonebook, &Me->Params, 0xFFFFFFFF, (LPVOID)hDlg, &Me->Link);
            if (Error != ERROR_SUCCESS)
                Failed(hDlg, Me, Error);
            return TRUE;

        case WM_RASDIALEVENT:
            if (!Me->Link)
                return TRUE;    /* still from the one that failed */
            if (lParam)
                Failed(hDlg, Me, (DWORD)lParam);
            else if (wParam == RASCS_Authenticate)
                SetSaid(hDlg, IDC_TEXT, IDS_SIGNINGIN, NULL, NULL);
            else if (wParam == RASCS_Connected)
            {
                Me->Done = TRUE;
                EndDialog(hDlg, IDOK);
            }
            return TRUE;

        case WM_COMMAND:
            if (LOWORD(wParam) == IDOK && IsWindowVisible(GetDlgItem(hDlg, IDOK)))
            {
                if (Me->Params.szUserName[0])
                    EndDialog(hDlg, IDRETRY);   /* to correct the password */
                else
                {
                    ShowDialing(hDlg, Me, TRUE);
                    PostMessageW(hDlg, WM_BEGIN, 0, 0);
                }
            }
            else if (LOWORD(wParam) == IDCANCEL)
            {
                HRASCONN Link = Me->Link;

                Me->Link = NULL;
                if (Link)
                {
                    Me->Error = ERROR_CANCELLED;
                    RasHangUpW(Link);
                }
                EndDialog(hDlg, IDCANCEL);
            }
            return TRUE;

        case WM_DESTROY:
            Unbold(hDlg, IDC_TITLE);
            break;
    }
    return FALSE;
}

static INT_PTR CALLBACK LoginProc(HWND hDlg, UINT Message, WPARAM wParam, LPARAM lParam)
{
    DIALING *Me = (DIALING *)GetWindowLongPtrW(hDlg, DWLP_USER);
    WCHAR Password[PWLEN + 1];
    BOOL Kept = FALSE, Again;

    switch (Message)
    {
        case WM_INITDIALOG:
            Me = (DIALING *)lParam;
            SetWindowLongPtrW(hDlg, DWLP_USER, lParam);
            SetSaid(hDlg, 0, IDS_CONNECTTITLE, Me->Entry->Name, NULL);
            SetDlgItemTextW(hDlg, IDC_TITLE, Me->Entry->Name);
            Bold(hDlg, IDC_TITLE);
            Again = Me->Error && Me->Error != ERROR_AUTHENTICATION_FAILURE;
            if (Again)      /* it wasn't about the password: don't have it typed again */
                lstrcpynW(Password, Me->Params.szPassword, _countof(Password));
            RasGetEntryDialParamsW(Me->Entry->Phonebook, &Me->Params, &Kept);
            SendDlgItemMessageW(hDlg, IDC_USER, EM_LIMITTEXT, UNLEN, 0);
            SendDlgItemMessageW(hDlg, IDC_PASSWORD, EM_LIMITTEXT, PWLEN, 0);
            SendDlgItemMessageW(hDlg, IDC_DOMAIN, EM_LIMITTEXT, DNLEN, 0);
            SetDlgItemTextW(hDlg, IDC_USER, Me->Params.szUserName);
            SetDlgItemTextW(hDlg, IDC_PASSWORD, Again ? Password : Kept ? Me->Params.szPassword : L"");
            SecureZeroMemory(Password, sizeof(Password));
            SetDlgItemTextW(hDlg, IDC_DOMAIN, Me->Params.szDomain);
            CheckDlgButton(hDlg, IDC_KEEP, Kept);
            Place(hDlg, Me->Entry->hOwner);
            SetFocus(GetDlgItem(hDlg, Me->Params.szUserName[0] ? IDC_PASSWORD : IDC_USER));
            return FALSE;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_PROPERTIES:
                {
                    ENTRYREF Entry = *Me->Entry;

                    Entry.hOwner = hDlg;
                    EntryWindow(&Entry);
                    break;
                }
                case IDOK:
                    GetDlgItemTextW(hDlg, IDC_USER, Me->Params.szUserName, _countof(Me->Params.szUserName));
                    GetDlgItemTextW(hDlg, IDC_PASSWORD, Me->Params.szPassword, _countof(Me->Params.szPassword));
                    GetDlgItemTextW(hDlg, IDC_DOMAIN, Me->Params.szDomain, _countof(Me->Params.szDomain));
                    if (!Me->Params.szUserName[0])
                    {
                        SetFocus(GetDlgItem(hDlg, IDC_USER));
                        break;
                    }
                    RasSetEntryDialParamsW(Me->Entry->Phonebook, &Me->Params, !IsDlgButtonChecked(hDlg, IDC_KEEP));
                    EndDialog(hDlg, IDOK);
                    break;
                case IDCANCEL:
                    EndDialog(hDlg, IDCANCEL);
                    break;
            }
            return TRUE;

        case WM_DESTROY:
            Unbold(hDlg, IDC_TITLE);
            break;
    }
    return FALSE;
}

DWORD DialWindow(PENTRYREF Entry, LPCWSTR Number)
{
    DWORD Kind = PawRasGetKind(Entry->Phonebook, Entry->Name), Error;
    DIALING *Me;
    INT_PTR Answer;
    LPWSTR Text;

    if (FindLink(Entry->Phonebook, Entry->Name))
        return ERROR_SUCCESS;
    if (Kind != PAWVPN_WIREGUARD && Kind != PAWVPN_SSTP)
    {
        WCHAR Words[512];

        Error = RasValidateEntryNameW(Entry->Phonebook, Entry->Name) == ERROR_ALREADY_EXISTS ?
                ERROR_DEVICETYPE_DOES_NOT_EXIST : ERROR_CANNOT_FIND_PHONEBOOK_ENTRY;
        ErrorWords(Error, Words, _countof(Words));
        Text = Error == ERROR_DEVICETYPE_DOES_NOT_EXIST ? Say(IDS_NOKIND) : NULL;
        Ask(Entry->hOwner, Entry->Name, Text ? Text : Words, MB_ICONEXCLAMATION);
        LocalFree(Text);
        return Error;
    }
    Me = calloc(1, sizeof(*Me));
    if (!Me)
        return ERROR_OUTOFMEMORY;
    Me->Entry = Entry;
    Me->Params.dwSize = sizeof(Me->Params);
    lstrcpynW(Me->Params.szEntryName, Entry->Name, _countof(Me->Params.szEntryName));
    do
    {
        if (Kind != PAWVPN_WIREGUARD &&
            DialogBoxParamW(hDllInstance, MAKEINTRESOURCEW(IDD_LOGIN), Entry->hOwner, LoginProc, (LPARAM)Me) != IDOK)
        {
            Me->Error = ERROR_CANCELLED;
            break;
        }
        if (Number)
            lstrcpynW(Me->Params.szPhoneNumber, Number, _countof(Me->Params.szPhoneNumber));
        Answer = DialogBoxParamW(hDllInstance, MAKEINTRESOURCEW(IDD_DIALING), Entry->hOwner, DialingProc, (LPARAM)Me);
        if (Answer == -1)
            Me->Error = GetLastError();
    } while (Answer == IDRETRY);
    Error = Me->Done ? ERROR_SUCCESS : Me->Error ? Me->Error : ERROR_CANCELLED;
    SecureZeroMemory(Me, sizeof(*Me));
    free(Me);
    TellShell();
    return Error;
}
