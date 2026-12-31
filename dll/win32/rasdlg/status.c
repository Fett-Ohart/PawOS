/*
 * PROJECT:     PawOS Remote Access windows
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The status of a connection
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "rasdlg.h"

/* Without blinking */
static void SetText(HWND hDlg, UINT Item, LPCWSTR Text)
{
    WCHAR Old[300];

    GetDlgItemTextW(hDlg, Item, Old, _countof(Old));
    if (lstrcmpW(Old, Text))
        SetDlgItemTextW(hDlg, Item, Text);
}

static void Amount(HWND hDlg, UINT Item, ULONGLONG Bytes)
{
    WCHAR Text[64];

    StrFormatByteSizeW(Bytes, Text, _countof(Text));
    SetText(hDlg, Item, Text);
}

static void Update(HWND hDlg, PENTRYREF Entry)
{
    static const UINT Details[] = { IDC_DURATION, IDC_ADDRESS, IDC_HEARD, IDC_SENT, IDC_RECEIVED };
    HRASCONN hLink = FindLink(Entry->Phonebook, Entry->Name);
    PPAWVPN_LINK Link = calloc(1, sizeof(*Link));
    WCHAR Text[100];
    LPWSTR Words;
    BYTE *b;
    DWORD i;
    BOOL Up;

    if (!Link)
        return;
    Up = hLink && PawRasGetLink(hLink, Link) == ERROR_SUCCESS && Link->State == RASCS_Connected;
    LoadStringW(hDllInstance, Up ? IDS_CONNECTED : IDS_NOTCONNECTED, Text, _countof(Text));
    SetText(hDlg, IDC_STATE, Text);
    EnableWindow(GetDlgItem(hDlg, IDC_HANGUP), Up);
    if (!Up)
    {
        for (i = 0; i < _countof(Details); i++)
            SetText(hDlg, Details[i], L"");
        free(Link);
        return;
    }
    if (Link->Seconds >= 86400)
        _snwprintf(Text, _countof(Text), L"%lu d %02lu:%02lu:%02lu", Link->Seconds / 86400,
                   Link->Seconds / 3600 % 24, Link->Seconds / 60 % 60, Link->Seconds % 60);
    else
        _snwprintf(Text, _countof(Text), L"%02lu:%02lu:%02lu", Link->Seconds / 3600,
                   Link->Seconds / 60 % 60, Link->Seconds % 60);
    SetText(hDlg, IDC_DURATION, Text);
    SetText(hDlg, IDC_SERVER, Link->Server);
    b = (BYTE *)&Link->Address;
    _snwprintf(Text, _countof(Text), L"%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
    SetText(hDlg, IDC_ADDRESS, Text);
    _snwprintf(Text, _countof(Text), L"%lu", Link->SinceContact);
    Words = Link->SinceContact == ~0u ? Say(IDS_NEVER) : Say(IDS_AGO, Text);
    SetText(hDlg, IDC_HEARD, Words ? Words : L"");
    LocalFree(Words);
    Amount(hDlg, IDC_SENT, Link->BytesOut);
    Amount(hDlg, IDC_RECEIVED, Link->BytesIn);
    free(Link);
}

static INT_PTR CALLBACK StatusProc(HWND hDlg, UINT Message, WPARAM wParam, LPARAM lParam)
{
    PENTRYREF Entry = (PENTRYREF)GetWindowLongPtrW(hDlg, DWLP_USER);

    switch (Message)
    {
        case WM_INITDIALOG:
            Entry = (PENTRYREF)((PROPSHEETPAGEW *)lParam)->lParam;
            SetWindowLongPtrW(hDlg, DWLP_USER, (LONG_PTR)Entry);
            Place(GetParent(hDlg), Entry->hOwner);
            Update(hDlg, Entry);
            SetTimer(hDlg, 1, 1000, NULL);
            return TRUE;

        case WM_TIMER:
            Update(hDlg, Entry);
            return TRUE;

        case WM_COMMAND:
            if (LOWORD(wParam) == IDC_PROPERTIES)
            {
                ENTRYREF Copy = *Entry;

                Copy.hOwner = GetParent(hDlg);
                EntryWindow(&Copy);
            }
            else if (LOWORD(wParam) == IDC_HANGUP)
            {
                HRASCONN Link = FindLink(Entry->Phonebook, Entry->Name);
                DWORD Error = Link ? RasHangUpW(Link) : ERROR_SUCCESS;
                WCHAR Words[512];

                TellShell();
                if (Error == ERROR_SUCCESS)
                    PropSheet_PressButton(GetParent(hDlg), PSBTN_CANCEL);
                else
                {
                    ErrorWords(Error, Words, _countof(Words));
                    Ask(GetParent(hDlg), Entry->Name, Words, MB_ICONEXCLAMATION);
                }
            }
            return TRUE;

        case WM_DESTROY:
            KillTimer(hDlg, 1);
            break;
    }
    return FALSE;
}

/* PSM_CANCELTOCLOSE greys Cancel out; only the one that closes should be there */
static int CALLBACK SheetProc(HWND hSheet, UINT Message, LPARAM lParam)
{
    if (Message == PSCB_INITIALIZED)
    {
        SetSaid(hSheet, IDOK, IDS_CLOSE, NULL, NULL);
        RECT Place;

        GetWindowRect(GetDlgItem(hSheet, IDCANCEL), &Place);
        MapWindowPoints(NULL, hSheet, (POINT *)&Place, 2);
        ShowWindow(GetDlgItem(hSheet, IDCANCEL), SW_HIDE);
        SetWindowPos(GetDlgItem(hSheet, IDOK), NULL, Place.left, Place.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    }
    return 0;
}

void StatusWindow(PENTRYREF Entry)
{
    PROPSHEETPAGEW Page = { sizeof(Page) };
    PROPSHEETHEADERW Sheet = { sizeof(Sheet) };
    LPWSTR Title = Say(IDS_STATUSTITLE, Entry->Name);

    Page.hInstance = Sheet.hInstance = hDllInstance;
    Page.lParam = (LPARAM)Entry;
    Page.pszTemplate = MAKEINTRESOURCEW(IDD_STATUSPAGE);
    Page.pfnDlgProc = StatusProc;
    Sheet.dwFlags = PSH_PROPSHEETPAGE | PSH_NOAPPLYNOW | PSH_NOCONTEXTHELP | PSH_USEICONID | PSH_USECALLBACK;
    Sheet.pfnCallback = SheetProc;
    Sheet.hwndParent = Entry->hOwner;
    Sheet.pszIcon = MAKEINTRESOURCEW(IDI_CONNECTION);
    Sheet.pszCaption = Title;
    Sheet.nPages = 1;
    Sheet.ppsp = &Page;
    PropertySheetW(&Sheet);
    LocalFree(Title);
}
