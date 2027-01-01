/*
 * PROJECT:     PawOS Remote Access windows
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What other programs call, and small helpers
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "rasdlg.h"

HINSTANCE hDllInstance;

BOOL WINAPI DllMain(HINSTANCE hInstance, DWORD Reason, LPVOID Reserved)
{
    if (Reason == DLL_PROCESS_ATTACH)
    {
        hDllInstance = hInstance;
        DisableThreadLibraryCalls(hInstance);
    }
    return TRUE;
}

/* HELPERS ********************************************************************/

LPWSTR Say(UINT Id, ...)
{
    WCHAR Format[512];
    LPWSTR Text = NULL;
    va_list Args;

    if (!LoadStringW(hDllInstance, Id, Format, _countof(Format)))
        Format[0] = 0;
    va_start(Args, Id);
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_STRING, Format, 0, 0,
                   (LPWSTR)&Text, 0, &Args);
    va_end(Args);
    return Text;
}

void SetSaid(HWND hDlg, UINT Item, UINT Id, LPCWSTR One, LPCWSTR Two)
{
    LPWSTR Text = Say(Id, One, Two);

    if (Item)
        SetDlgItemTextW(hDlg, Item, Text ? Text : L"");
    else
        SetWindowTextW(hDlg, Text ? Text : L"");
    LocalFree(Text);
}

int Ask(HWND hOwner, LPCWSTR Title, LPCWSTR Text, UINT Type)
{
    WCHAR Usual[64];

    if (!Title)
    {
        LoadStringW(hDllInstance, IDS_TITLE, Usual, _countof(Usual));
        Title = Usual;
    }
    return MessageBoxW(hOwner, Text ? Text : L"", Title, Type);
}

void ErrorWords(DWORD Error, LPWSTR Text, DWORD Size)
{
    Text[0] = 0;
    if (((Error >= RASBASE && Error <= RASBASE + 300) || HRESULT_FACILITY(Error) == FACILITY_CERT ||
         Error == (DWORD)TRUST_E_CERT_SIGNATURE) && RasGetErrorStringW(Error, Text, Size) == ERROR_SUCCESS && Text[0])
        return;
    if (!FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, Error, 0, Text, Size, NULL))
        _snwprintf(Text, Size, L"%lu", Error);
    Text[Size - 1] = 0;
}

HRASCONN FindLink(LPCWSTR Phonebook, LPCWSTR Name)
{
    DWORD Size = PAWVPN_MAX_LINKS * sizeof(RASCONNW), Count = 0, i;
    RASCONNW *All = calloc(1, Size);
    HRASCONN Found = NULL;

    if (!All)
        return NULL;
    All->dwSize = sizeof(*All);
    if (RasEnumConnectionsW(All, &Size, &Count) == ERROR_SUCCESS)
        for (i = 0; i < Count && !Found; i++)
            if (!lstrcmpiW(All[i].szEntryName, Name) && (!Phonebook || !lstrcmpiW(All[i].szPhonebook, Phonebook)))
                Found = All[i].hrasconn;
    free(All);
    return Found;
}

void TellShell(void)
{
    LPITEMIDLIST Folder;

    if (SUCCEEDED(SHGetFolderLocation(NULL, CSIDL_CONNECTIONS, NULL, 0, &Folder)))
    {
        SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_IDLIST | SHCNF_FLUSH, Folder, NULL);
        CoTaskMemFree(Folder);
    }
}

void Bold(HWND hDlg, UINT Item)
{
    HFONT hFont = (HFONT)SendMessageW(hDlg, WM_GETFONT, 0, 0);
    LOGFONTW Font;

    if (!hFont)
        hFont = GetStockObject(DEFAULT_GUI_FONT);
    if (GetObjectW(hFont, sizeof(Font), &Font))
    {
        Font.lfWeight = FW_BOLD;
        SendDlgItemMessageW(hDlg, Item, WM_SETFONT, (WPARAM)CreateFontIndirectW(&Font), TRUE);
    }
}

void Unbold(HWND hDlg, UINT Item)
{
    HFONT hFont = (HFONT)SendDlgItemMessageW(hDlg, Item, WM_GETFONT, 0, 0);

    if (hFont && hFont != (HFONT)SendMessageW(hDlg, WM_GETFONT, 0, 0))
        DeleteObject(hFont);
}

/* In the middle of its owner or of the screen */
void Place(HWND hDlg, HWND hOwner)
{
    MONITORINFO Info = { sizeof(Info) };
    RECT Me, There;
    int x, y;

    GetWindowRect(hDlg, &Me);
    GetMonitorInfoW(MonitorFromWindow(hOwner ? hOwner : hDlg, MONITOR_DEFAULTTOPRIMARY), &Info);
    if (!hOwner || !IsWindowVisible(hOwner) || IsIconic(hOwner) || !GetWindowRect(hOwner, &There))
        There = Info.rcWork;
    x = (There.left + There.right - (Me.right - Me.left)) / 2;
    y = (There.top + There.bottom - (Me.bottom - Me.top)) / 2;
    x = max(Info.rcWork.left, min(x, Info.rcWork.right - (Me.right - Me.left)));
    y = max(Info.rcWork.top, min(y, Info.rcWork.bottom - (Me.bottom - Me.top)));
    SetWindowPos(hDlg, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

static void Begin(PENTRYREF Entry, HWND hOwner, LPCWSTR Phonebook, LPCWSTR Name)
{
    INITCOMMONCONTROLSEX Controls = { sizeof(Controls), ICC_WIN95_CLASSES | ICC_PROGRESS_CLASS };

    InitCommonControlsEx(&Controls);
    ZeroMemory(Entry, sizeof(*Entry));
    Entry->hOwner = hOwner;
    Entry->Phonebook = Phonebook && *Phonebook ? Phonebook : NULL;
    if (Name)
        lstrcpynW(Entry->Name, Name, _countof(Entry->Name));
}

static LPWSTR Wide(LPCSTR Text)
{
    int Size;
    LPWSTR Result;

    if (!Text)
        return NULL;
    Size = MultiByteToWideChar(CP_ACP, 0, Text, -1, NULL, 0);
    Result = malloc(Size * sizeof(WCHAR));
    if (Result)
        MultiByteToWideChar(CP_ACP, 0, Text, -1, Result, Size);
    return Result;
}

/* FOR PROGRAMS ***************************************************************/

/* They return FALSE with dwError 0 if the person has changed their mind */
static BOOL Answer(DWORD Error, DWORD *To)
{
    *To = Error == ERROR_CANCELLED ? 0 : Error;
    return Error == ERROR_SUCCESS;
}

BOOL WINAPI RasDialDlgW(LPWSTR Phonebook, LPWSTR Name, LPWSTR Number, LPRASDIALDLG Info)
{
    ENTRYREF Entry;

    if (!Info)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (Info->dwSize < FIELD_OFFSET(RASDIALDLG, reserved))
        return Answer(ERROR_INVALID_SIZE, &Info->dwError);
    if (!Name || !*Name)
        return Answer(ERROR_CANNOT_FIND_PHONEBOOK_ENTRY, &Info->dwError);
    Begin(&Entry, Info->hwndOwner, Phonebook, Name);
    return Answer(DialWindow(&Entry, Number), &Info->dwError);
}

BOOL WINAPI RasDialDlgA(LPSTR Phonebook, LPSTR Name, LPSTR Number, LPRASDIALDLG Info)
{
    LPWSTR PhonebookW = Wide(Phonebook), NameW = Wide(Name), NumberW = Wide(Number);
    BOOL Ok = RasDialDlgW(PhonebookW, NameW, NumberW, Info);

    free(PhonebookW);
    free(NameW);
    free(NumberW);
    return Ok;
}

BOOL WINAPI RasEntryDlgW(LPWSTR Phonebook, LPWSTR Name, LPRASENTRYDLGW Info)
{
    ENTRYREF Entry;
    DWORD Error;

    if (!Info)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (Info->dwSize < FIELD_OFFSET(RASENTRYDLGW, reserved))
        return Answer(ERROR_INVALID_SIZE, &Info->dwError);
    Begin(&Entry, Info->hwndOwner, Phonebook, Name);
    if ((Info->dwFlags & (RASEDFLAG_NewEntry | RASEDFLAG_CloneEntry)) || !Entry.Name[0])
        Error = Wizard(&Entry);
    else
        Error = EntryWindow(&Entry);
    if (Error == ERROR_SUCCESS)
        lstrcpynW(Info->szEntry, Entry.Name, _countof(Info->szEntry));
    return Answer(Error, &Info->dwError);
}

BOOL WINAPI RasEntryDlgA(LPSTR Phonebook, LPSTR Name, LPRASENTRYDLGA Info)
{
    LPWSTR PhonebookW, NameW;
    RASENTRYDLGW InfoW;
    BOOL Ok;

    if (!Info)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (Info->dwSize < FIELD_OFFSET(RASENTRYDLGA, reserved))
        return Answer(ERROR_INVALID_SIZE, &Info->dwError);
    ZeroMemory(&InfoW, sizeof(InfoW));
    InfoW.dwSize = sizeof(InfoW);
    InfoW.hwndOwner = Info->hwndOwner;
    InfoW.dwFlags = Info->dwFlags;
    PhonebookW = Wide(Phonebook);
    NameW = Wide(Name);
    Ok = RasEntryDlgW(PhonebookW, NameW, &InfoW);
    free(PhonebookW);
    free(NameW);
    Info->dwError = InfoW.dwError;
    if (Ok)
        WideCharToMultiByte(CP_ACP, 0, InfoW.szEntry, -1, Info->szEntry, sizeof(Info->szEntry), NULL, NULL);
    return Ok;
}

BOOL WINAPI RasPhonebookDlgW(LPWSTR Phonebook, LPWSTR Name, LPRASPBDLGW Info)
{
    ENTRYREF Entry;

    if (!Info)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (Info->dwSize < FIELD_OFFSET(RASPBDLGW, reserved))
        return Answer(ERROR_INVALID_SIZE, &Info->dwError);
    Begin(&Entry, Info->hwndOwner, Phonebook, Name);
    return Answer(PhonebookWindow(&Entry, Info), &Info->dwError);
}

typedef struct
{
    RASPBDLGFUNCA Function;
    ULONG_PTR Id;
} ANSITELL;

static VOID WINAPI TellAnsi(DWORD Id, DWORD Event, LPWSTR Text, LPVOID Data)
{
    /* The number that the program gave has 32 bits here, so what we keep has to come from elsewhere */
    static ANSITELL *Mine;
    CHAR Ansi[RAS_MaxEntryName + 1] = "";

    if (Event == ~0u)
    {
        Mine = Data;
        return;
    }
    if (Text)
        WideCharToMultiByte(CP_ACP, 0, Text, -1, Ansi, sizeof(Ansi), NULL, NULL);
    if (Mine)
        Mine->Function((DWORD)Mine->Id, Event, Ansi, Data);
}

BOOL WINAPI RasPhonebookDlgA(LPSTR Phonebook, LPSTR Name, LPRASPBDLGA Info)
{
    LPWSTR PhonebookW, NameW;
    RASPBDLGW InfoW;
    ANSITELL Tell;
    BOOL Ok;

    if (!Info)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (Info->dwSize < FIELD_OFFSET(RASPBDLGA, reserved))
        return Answer(ERROR_INVALID_SIZE, &Info->dwError);
    CopyMemory(&InfoW, Info, FIELD_OFFSET(RASPBDLGA, reserved));
    InfoW.dwSize = sizeof(InfoW);
    InfoW.pCallback = NULL;
    if (Info->pCallback)
    {
        Tell.Function = Info->pCallback;
        Tell.Id = Info->dwCallbackId;
        TellAnsi(0, ~0u, NULL, &Tell);
        InfoW.pCallback = TellAnsi;
    }
    PhonebookW = Wide(Phonebook);
    NameW = Wide(Name);
    Ok = RasPhonebookDlgW(PhonebookW, NameW, &InfoW);
    free(PhonebookW);
    free(NameW);
    TellAnsi(0, ~0u, NULL, NULL);
    Info->dwError = InfoW.dwError;
    return Ok;
}

/* The status of a device. Windows NT 4 had it, later versions only answer */
BOOL WINAPI RasMonitorDlgW(LPWSTR Device, LPRASMONITORDLG Info)
{
    if (Info)
        Info->dwError = ERROR_CALL_NOT_IMPLEMENTED;
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

BOOL WINAPI RasMonitorDlgA(LPSTR Device, LPRASMONITORDLG Info)
{
    return RasMonitorDlgW(NULL, Info);
}

/* FOR PAWOS ITSELF ***********************************************************/

void WINAPI PawRasStatusDlg(HWND hOwner, LPCWSTR Phonebook, LPCWSTR Name)
{
    ENTRYREF Entry;

    Begin(&Entry, hOwner, Phonebook, Name);
    StatusWindow(&Entry);
}

DWORD WINAPI PawRasHangUp(LPCWSTR Phonebook, LPCWSTR Name)
{
    HRASCONN Link = FindLink(Phonebook, Name);
    DWORD Error = Link ? RasHangUpW(Link) : ERROR_NO_CONNECTION;

    if (Error == ERROR_SUCCESS)
        TellShell();
    return Error;
}

BOOL WINAPI PawRasRemoveDlg(HWND hOwner, LPCWSTR Phonebook, LPCWSTR Name)
{
    ENTRYREF Entry;

    Begin(&Entry, hOwner, Phonebook, Name);
    return RemoveAsked(&Entry);
}

void WINAPI PawRasShortcut(LPCWSTR Phonebook, LPCWSTR Name)
{
    MakeShortcut(Name, Phonebook);
}
