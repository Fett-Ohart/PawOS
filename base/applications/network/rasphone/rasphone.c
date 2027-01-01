/*
 * PROJECT:     PawOS Remote Access windows
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     rasphone: the windows about connections, for shortcuts and Network Connections
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * rasphone [-f file] [-a | -e | -d | -h | -l | -r | -s] [connection]
 * -a: new, -e: properties, -d: connect, -h: disconnect, -l: shortcut on the desktop,
 * -r: delete, -s: status. Nothing: the list
 */

#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <shellapi.h>
#include <rasdlg.h>

void WINAPI PawRasStatusDlg(HWND hOwner, LPCWSTR Phonebook, LPCWSTR Name);
DWORD WINAPI PawRasHangUp(LPCWSTR Phonebook, LPCWSTR Name);
void WINAPI PawRasShortcut(LPCWSTR Phonebook, LPCWSTR Name);
BOOL WINAPI PawRasRemoveDlg(HWND hOwner, LPCWSTR Phonebook, LPCWSTR Name);

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hBefore, LPWSTR Line, int Show)
{
    LPWSTR *Args, Phonebook = NULL, Name = NULL;
    RASDIALDLG Dial = { sizeof(Dial) };
    RASENTRYDLGW Edit = { sizeof(Edit) };
    RASPBDLGW Book = { sizeof(Book) };
    WCHAR Do = 0;
    int Count, i;

    Args = CommandLineToArgvW(GetCommandLineW(), &Count);
    for (i = 1; Args && i < Count; i++)
    {
        if (Args[i][0] != L'-' && Args[i][0] != L'/')
            Name = Args[i];
        else if ((Args[i][1] | 0x20) == L'f' && i + 1 < Count)
            Phonebook = Args[++i];
        else
            Do = Args[i][1] | 0x20;
    }
    if (!Name && Do != L'a')
        Do = 0;
    switch (Do)
    {
        case L'a':
            Edit.dwFlags = RASEDFLAG_NewEntry;
            /* fall through */
        case L'e':
            return !RasEntryDlgW(Phonebook, Name, &Edit);
        case L'd':
        case L't':
            return !RasDialDlgW(Phonebook, Name, NULL, &Dial);
        case L'h':
            return PawRasHangUp(Phonebook, Name);
        case L'r':
            return !PawRasRemoveDlg(NULL, Phonebook, Name);
        case L'l':
            PawRasShortcut(Phonebook, Name);
            return 0;
        case L's':
            PawRasStatusDlg(NULL, Phonebook, Name);
            return 0;
        default:
            return !RasPhonebookDlgW(Phonebook, Name, &Book);
    }
}
