/*
 * PROJECT:     PawOS Remote Access windows
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The list of connections
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "rasdlg.h"

typedef struct
{
    PENTRYREF Entry;
    LPRASPBDLGW Info;
    LPRASENTRYNAMEW Names;
    DWORD Error;
} BOOK;

static void TellProgram(BOOK *Me, DWORD Event, LPWSTR Name)
{
    if (Me->Info && Me->Info->pCallback)
        Me->Info->pCallback((DWORD)Me->Info->dwCallbackId, Event, Name, NULL);
}

BOOL RemoveAsked(PENTRYREF Entry)
{
    HRASCONN Link = FindLink(Entry->Phonebook, Entry->Name);
    LPWSTR Text = Say(Link ? IDS_REMOVELIVE : IDS_REMOVE, Entry->Name);
    WCHAR Words[512];
    DWORD Error;
    int Answer = Ask(Entry->hOwner, NULL, Text, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2);

    LocalFree(Text);
    if (Answer != IDYES)
        return FALSE;
    if (Link)
        RasHangUpW(Link);
    Error = RasDeleteEntryW(Entry->Phonebook, Entry->Name);
    TellShell();
    if (Error == ERROR_SUCCESS)
        return TRUE;
    ErrorWords(Error, Words, _countof(Words));
    Ask(Entry->hOwner, Entry->Name, Words, MB_ICONEXCLAMATION);
    return FALSE;
}

static void Fill(HWND hDlg, BOOK *Me, LPCWSTR Choose)
{
    HWND hList = GetDlgItem(hDlg, IDC_LIST);
    DWORD Size = 0, Count = 0, i;
    LRESULT Index;

    SendMessageW(hList, WM_SETREDRAW, FALSE, 0);
    SendMessageW(hList, LB_RESETCONTENT, 0, 0);
    free(Me->Names);
    Me->Names = NULL;
    RasEnumEntriesW(NULL, Me->Entry->Phonebook, NULL, &Size, &Count);
    if (Size)
        Me->Names = calloc(1, Size);
    if (Me->Names)
    {
        Me->Names->dwSize = sizeof(*Me->Names);
        if (RasEnumEntriesW(NULL, Me->Entry->Phonebook, Me->Names, &Size, &Count) != ERROR_SUCCESS)
            Count = 0;
        for (i = 0; i < Count; i++)
        {
            LPWSTR Name = Me->Names[i].szEntryName;
            LPWSTR Text = FindLink(Me->Names[i].szPhonebookPath, Name) ? Say(IDS_LISTCONNECTED, Name) : NULL;

            Index = SendMessageW(hList, LB_ADDSTRING, 0, (LPARAM)(Text ? Text : Name));
            LocalFree(Text);
            SendMessageW(hList, LB_SETITEMDATA, Index, i);
        }
        for (i = 0; Choose && i < Count; i++)
        {
            LRESULT Item = SendMessageW(hList, LB_GETITEMDATA, i, 0);

            if (Item != LB_ERR && !lstrcmpiW(Me->Names[Item].szEntryName, Choose))
                SendMessageW(hList, LB_SETCURSEL, i, 0);
        }
        if (Count && SendMessageW(hList, LB_GETCURSEL, 0, 0) == LB_ERR)
            SendMessageW(hList, LB_SETCURSEL, 0, 0);
    }
    SendMessageW(hList, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(hList, NULL, TRUE);
    EnableWindow(GetDlgItem(hDlg, IDOK), Count);
    EnableWindow(GetDlgItem(hDlg, IDC_PROPERTIES), Count);
    EnableWindow(GetDlgItem(hDlg, IDC_DELETE), Count);
}

static BOOL Chosen(HWND hDlg, BOOK *Me, PENTRYREF Entry)
{
    LRESULT Index = SendDlgItemMessageW(hDlg, IDC_LIST, LB_GETCURSEL, 0, 0);

    if (Index == LB_ERR || !Me->Names)
        return FALSE;
    Index = SendDlgItemMessageW(hDlg, IDC_LIST, LB_GETITEMDATA, Index, 0);
    Entry->hOwner = hDlg;
    Entry->Phonebook = Me->Names[Index].szPhonebookPath;
    lstrcpynW(Entry->Name, Me->Names[Index].szEntryName, _countof(Entry->Name));
    return TRUE;
}

static INT_PTR CALLBACK BookProc(HWND hDlg, UINT Message, WPARAM wParam, LPARAM lParam)
{
    BOOK *Me = (BOOK *)GetWindowLongPtrW(hDlg, DWLP_USER);
    ENTRYREF Entry;

    switch (Message)
    {
        case WM_INITDIALOG:
            Me = (BOOK *)lParam;
            SetWindowLongPtrW(hDlg, DWLP_USER, lParam);
            SendMessageW(hDlg, WM_SETICON, ICON_BIG,
                         (LPARAM)LoadIconW(hDllInstance, MAKEINTRESOURCEW(IDI_CONNECTION)));
            Place(hDlg, Me->Entry->hOwner);
            Fill(hDlg, Me, Me->Entry->Name);
            return TRUE;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_LIST:
                    if (HIWORD(wParam) != LBN_DBLCLK)
                        break;
                    /* fall through */
                case IDOK:
                    if (!Chosen(hDlg, Me, &Entry))
                        break;
                    TellProgram(Me, RASPBDEVENT_DialEntry, Entry.Name);
                    Me->Error = DialWindow(&Entry, NULL);
                    if (Me->Error == ERROR_SUCCESS)
                        EndDialog(hDlg, IDOK);
                    else
                        Fill(hDlg, Me, Entry.Name);
                    break;

                case IDC_NEW:
                    ZeroMemory(&Entry, sizeof(Entry));
                    Entry.hOwner = hDlg;
                    Entry.Phonebook = Me->Entry->Phonebook;
                    if (Wizard(&Entry) == ERROR_SUCCESS)
                    {
                        TellProgram(Me, RASPBDEVENT_AddEntry, Entry.Name);
                        Fill(hDlg, Me, Entry.Name);
                    }
                    break;

                case IDC_PROPERTIES:
                    if (Chosen(hDlg, Me, &Entry) && EntryWindow(&Entry) == ERROR_SUCCESS)
                        TellProgram(Me, RASPBDEVENT_EditEntry, Entry.Name);
                    break;

                case IDC_DELETE:
                    if (Chosen(hDlg, Me, &Entry) && RemoveAsked(&Entry))
                    {
                        TellProgram(Me, RASPBDEVENT_RemoveEntry, Entry.Name);
                        Fill(hDlg, Me, NULL);
                    }
                    break;

                case IDCANCEL:
                    EndDialog(hDlg, IDCANCEL);
                    break;
            }
            return TRUE;
    }
    return FALSE;
}

DWORD PhonebookWindow(PENTRYREF Entry, LPRASPBDLGW Info)
{
    BOOK Me = { Entry, Info, NULL, ERROR_CANCELLED };
    INT_PTR Answer = DialogBoxParamW(hDllInstance, MAKEINTRESOURCEW(IDD_PHONEBOOK), Entry->hOwner, BookProc,
                                     (LPARAM)&Me);

    free(Me.Names);
    if (Answer == IDOK)
        return ERROR_SUCCESS;
    return Answer == -1 ? GetLastError() : ERROR_CANCELLED;
}
