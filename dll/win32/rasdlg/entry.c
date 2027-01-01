/*
 * PROJECT:     PawOS Remote Access windows
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The properties of a connection, and choosing a WireGuard file
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "rasdlg.h"

typedef struct
{
    PENTRYREF Entry;
    LPSTR File;                 /* a new one was chosen */
    DWORD FileSize;
    DWORD Result;
} EDITING;

/* FILES **********************************************************************/

void DescribeFile(const WG_CONF *Conf, LPWSTR Text, DWORD Size)
{
    WCHAR Server[WGC_HOST + 8], Nets[200] = L"";
    BOOL All = FALSE;
    LPWSTR Words;
    WCHAR More[200] = L"";
    unsigned i, j, n = 0;

    Text[0] = Server[0] = 0;
    for (i = 0; i < (unsigned)Conf->peers && i < WG_MAX_PEERS; i++)
    {
        if (!Server[0] && Conf->peer[i].host[0])
            MultiByteToWideChar(CP_UTF8, 0, Conf->peer[i].host, -1, Server, _countof(Server));
        for (j = 0; j < Conf->peer[i].allowed_count; j++)
        {
            const BYTE *a = (const BYTE *)&Conf->peer[i].allowed[j].address;
            const BYTE *m = (const BYTE *)&Conf->peer[i].allowed[j].mask;
            WCHAR One[40];
            unsigned Bits = 0, k;

            for (k = 0; k < 32; k++)
                if (m[k / 8] & (0x80 >> (k % 8)))
                    Bits++;
            if (Bits <= 1)      /* also the way of two halves */
                All = TRUE;
            if (n++ < 4)
            {
                _snwprintf(One, _countof(One), L"%ls%u.%u.%u.%u/%u", n > 1 ? L", " : L"", a[0], a[1], a[2], a[3], Bits);
                lstrcatW(Nets, One);
            }
            else if (n == 5)
                lstrcatW(Nets, L", ...");
        }
    }
    Words = Say(All ? IDS_ALLTHROUGH : IDS_SOMETHROUGH, Server[0] ? Server : L"-", Nets);
    if (Conf->skipped_v6)
        LoadStringW(hDllInstance, IDS_NOV6, More, _countof(More));
    _snwprintf(Text, Size, L"%ls%ls", Words ? Words : L"", More);
    Text[Size - 1] = 0;
    LocalFree(Words);
}

LPSTR ChooseFile(HWND hOwner, DWORD *Size, WG_CONF *Conf, LPWSTR Path, DWORD PathSize)
{
    WCHAR Filter[200], Title[100], Words[300], Number[16];
    OPENFILENAMEW Open;
    LPWSTR p, Text;
    HANDLE hFile;
    LPSTR File = NULL;
    BYTE Raw[PAWVPN_MAX_SECRET];
    DWORD Read = 0, Error = ERROR_SUCCESS;
    int Line;

    LoadStringW(hDllInstance, IDS_FILTER, Filter, _countof(Filter));
    for (p = Filter; *p; p++)
        if (*p == L'|')
            *p = 0;
    LoadStringW(hDllInstance, IDS_CHOOSEFILE, Title, _countof(Title));
    ZeroMemory(&Open, sizeof(Open));
    Open.lStructSize = sizeof(Open);
    Open.hwndOwner = hOwner;
    Open.lpstrFilter = Filter;
    Path[0] = 0;
    Open.lpstrFile = Path;
    Open.nMaxFile = PathSize;
    Open.lpstrTitle = Title;
    Open.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR | OFN_DONTADDTORECENT;
    if (!GetOpenFileNameW(&Open))
        return NULL;

    hFile = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE || !ReadFile(hFile, Raw, sizeof(Raw), &Read, NULL))
        Error = GetLastError();
    if (hFile != INVALID_HANDLE_VALUE)
        CloseHandle(hFile);
    if (Error != ERROR_SUCCESS)
    {
        ErrorWords(Error, Words, _countof(Words));
        Text = Say(IDS_CANTREAD, Words);
        Ask(hOwner, NULL, Text, MB_ICONEXCLAMATION);
        LocalFree(Text);
        return NULL;
    }
    if (Read < sizeof(Raw))     /* a WireGuard file has one or two KB */
    {
        File = calloc(1, 3 * Read + 4);
        if (File && Read >= 2 && Raw[0] == 0xFF && Raw[1] == 0xFE)  /* Notepad's "Unicode" */
            WideCharToMultiByte(CP_UTF8, 0, (LPWSTR)Raw + 1, Read / 2 - 1, File, 3 * Read + 3, NULL, NULL);
        else if (File)
            CopyMemory(File, Raw, Read);
    }
    SecureZeroMemory(Raw, sizeof(Raw));
    Line = File ? wg_conf_read(Conf, File) : -1;
    if (Line)
    {
        _itow(Line, Number, 10);
        Text = Line > 0 ? Say(IDS_BADLINE, Number) : Say(IDS_BADFILE);
        Ask(hOwner, NULL, Text, MB_ICONEXCLAMATION);
        LocalFree(Text);
        if (File)
            SecureZeroMemory(File, strlen(File));
        free(File);
        return NULL;
    }
    *Size = (DWORD)strlen(File);
    /* Nobody here needs the keys */
    SecureZeroMemory(Conf->secret, sizeof(Conf->secret));
    return File;
}

/* PAGES **********************************************************************/

static void ShowFile(HWND hDlg, LPCSTR Text)
{
    LPWSTR Wide = calloc(2 * PAWVPN_MAX_SECRET, sizeof(WCHAR)), Lines = calloc(2 * PAWVPN_MAX_SECRET, sizeof(WCHAR));
    WG_CONF *Conf = calloc(1, sizeof(*Conf));
    WCHAR Words[600];
    DWORD i, n = 0;

    if (Wide && Lines && Conf)
    {
        MultiByteToWideChar(CP_UTF8, 0, Text, -1, Wide, PAWVPN_MAX_SECRET);
        for (i = 0; Wide[i]; i++)   /* a box for text wants both marks at the end of a line */
        {
            if (Wide[i] == L'\r')
                continue;
            if (Wide[i] == L'\n')
                Lines[n++] = L'\r';
            Lines[n++] = Wide[i];
        }
        SetDlgItemTextW(hDlg, IDC_CONTENT, Lines);
        /* Its keys are left out, so it isn't complete any more. What else it says has been read */
        wg_conf_read(Conf, Text);
        DescribeFile(Conf, Words, _countof(Words));
        SetDlgItemTextW(hDlg, IDC_TEXT, Words);
    }
    free(Conf);
    free(Wide);
    free(Lines);
}

static INT_PTR CALLBACK FileProc(HWND hDlg, UINT Message, WPARAM wParam, LPARAM lParam)
{
    EDITING *Me = (EDITING *)GetWindowLongPtrW(hDlg, DWLP_USER);

    switch (Message)
    {
        case WM_INITDIALOG:
        {
            LPSTR Text = calloc(1, PAWVPN_MAX_SECRET);

            Me = (EDITING *)((PROPSHEETPAGEW *)lParam)->lParam;
            SetWindowLongPtrW(hDlg, DWLP_USER, (LONG_PTR)Me);
            Place(GetParent(hDlg), Me->Entry->hOwner);
            if (Text && PawRasShow(Me->Entry->Phonebook, Me->Entry->Name, Text, PAWVPN_MAX_SECRET) == ERROR_SUCCESS)
                ShowFile(hDlg, Text);
            free(Text);
            return TRUE;
        }

        case WM_COMMAND:
            if (LOWORD(wParam) == IDC_BROWSE)
            {
                WG_CONF Conf;
                WCHAR Path[MAX_PATH];
                DWORD Size;
                LPSTR File = ChooseFile(GetParent(hDlg), &Size, &Conf, Path, _countof(Path)), Safe;

                if (!File)
                    return TRUE;
                Safe = calloc(1, Size + 1);
                if (Safe)
                {
                    wg_conf_redact(Safe, File);
                    ShowFile(hDlg, Safe);
                    free(Safe);
                }
                if (Me->File)
                    SecureZeroMemory(Me->File, Me->FileSize);
                free(Me->File);
                Me->File = File;
                Me->FileSize = Size;
            }
            return TRUE;

        case WM_NOTIFY:
            if (((NMHDR *)lParam)->code == PSN_APPLY)
            {
                WCHAR Words[512];
                LPWSTR Text;
                DWORD Error = ERROR_SUCCESS;

                if (Me->File)
                {
                    Error = PawRasSetWireGuard(Me->Entry->Phonebook, Me->Entry->Name, Me->File, Me->FileSize);
                    if (Error == ERROR_SUCCESS && FindLink(Me->Entry->Phonebook, Me->Entry->Name))
                    {
                        Text = Say(IDS_RECONNECT);
                        Ask(GetParent(hDlg), Me->Entry->Name, Text, MB_ICONINFORMATION);
                        LocalFree(Text);
                    }
                }
                if (Error != ERROR_SUCCESS)
                {
                    ErrorWords(Error, Words, _countof(Words));
                    Text = Say(IDS_NOTSAVED, Words);
                    Ask(GetParent(hDlg), NULL, Text, MB_ICONEXCLAMATION);
                    LocalFree(Text);
                }
                else
                    Me->Result = ERROR_SUCCESS;
                SetWindowLongPtrW(hDlg, DWLP_MSGRESULT, Error ? PSNRET_INVALID_NOCHANGEPAGE : PSNRET_NOERROR);
                return TRUE;
            }
            break;
    }
    return FALSE;
}

/* What can be chosen as type, in the order of the list */
static const struct { DWORD Strategy; LPCWSTR Name; } Kinds[] =
{
    { VS_Default, NULL },
    { VS_Ikev2Only, L"IKEv2" },
    { VS_SstpOnly, L"SSTP" },
};

static INT_PTR CALLBACK ServerProc(HWND hDlg, UINT Message, WPARAM wParam, LPARAM lParam)
{
    EDITING *Me = (EDITING *)GetWindowLongPtrW(hDlg, DWLP_USER);
    RASENTRYW Data = { sizeof(Data) };
    DWORD Size = sizeof(Data), Error, i;
    WCHAR Automatic[64];
    LRESULT Kind;

    switch (Message)
    {
        case WM_INITDIALOG:
            Me = (EDITING *)((PROPSHEETPAGEW *)lParam)->lParam;
            SetWindowLongPtrW(hDlg, DWLP_USER, (LONG_PTR)Me);
            Place(GetParent(hDlg), Me->Entry->hOwner);
            LoadStringW(hDllInstance, IDS_AUTOMATIC, Automatic, _countof(Automatic));
            for (i = 0; i < _countof(Kinds); i++)
                SendDlgItemMessageW(hDlg, IDC_KIND, CB_ADDSTRING, 0, (LPARAM)(Kinds[i].Name ? Kinds[i].Name : Automatic));
            SendDlgItemMessageW(hDlg, IDC_KIND, CB_SETCURSEL, 0, 0);
            SendDlgItemMessageW(hDlg, IDC_SERVER, EM_LIMITTEXT, RAS_MaxPhoneNumber, 0);
            if (RasGetEntryPropertiesW(Me->Entry->Phonebook, Me->Entry->Name, &Data, &Size, NULL, NULL) == ERROR_SUCCESS)
            {
                SetDlgItemTextW(hDlg, IDC_SERVER, Data.szLocalPhoneNumber);
                for (i = 0; i < _countof(Kinds); i++)
                    if (Data.dwVpnStrategy == Kinds[i].Strategy)
                        SendDlgItemMessageW(hDlg, IDC_KIND, CB_SETCURSEL, i, 0);
                CheckDlgButton(hDlg, IDC_EVERYTHING, !!(Data.dwfOptions & RASEO_RemoteDefaultGateway));
            }
            return TRUE;

        case WM_NOTIFY:
            if (((NMHDR *)lParam)->code == PSN_APPLY)
            {
                WCHAR Words[512];
                LPWSTR Text = NULL;

                Error = RasGetEntryPropertiesW(Me->Entry->Phonebook, Me->Entry->Name, &Data, &Size, NULL, NULL);
                GetDlgItemTextW(hDlg, IDC_SERVER, Data.szLocalPhoneNumber, _countof(Data.szLocalPhoneNumber));
                if (IsDlgButtonChecked(hDlg, IDC_EVERYTHING))
                    Data.dwfOptions |= RASEO_RemoteDefaultGateway;
                else
                    Data.dwfOptions &= ~RASEO_RemoteDefaultGateway;
                Kind = SendDlgItemMessageW(hDlg, IDC_KIND, CB_GETCURSEL, 0, 0);
                if (Kind >= 0 && Kind < _countof(Kinds))
                    Data.dwVpnStrategy = Kinds[Kind].Strategy;
                if (Error == ERROR_SUCCESS && !Data.szLocalPhoneNumber[0])
                {
                    Error = ERROR_BAD_PHONE_NUMBER;
                    Text = Say(IDS_NOSERVER);
                }
                if (Error == ERROR_SUCCESS)
                    Error = RasSetEntryPropertiesW(Me->Entry->Phonebook, Me->Entry->Name, &Data, sizeof(Data), NULL, 0);
                if (Error != ERROR_SUCCESS)
                {
                    ErrorWords(Error, Words, _countof(Words));
                    if (!Text)
                        Text = Say(IDS_NOTSAVED, Words);
                    Ask(GetParent(hDlg), NULL, Text, MB_ICONEXCLAMATION);
                    LocalFree(Text);
                }
                else
                    Me->Result = ERROR_SUCCESS;
                SetWindowLongPtrW(hDlg, DWLP_MSGRESULT, Error ? PSNRET_INVALID_NOCHANGEPAGE : PSNRET_NOERROR);
                return TRUE;
            }
            break;
    }
    return FALSE;
}

DWORD EntryWindow(PENTRYREF Entry)
{
    PROPSHEETPAGEW Page = { sizeof(Page) };
    PROPSHEETHEADERW Sheet = { sizeof(Sheet) };
    EDITING Me = { Entry, NULL, 0, ERROR_CANCELLED };
    WCHAR Words[512];
    LPWSTR Title;

    if (RasValidateEntryNameW(Entry->Phonebook, Entry->Name) != ERROR_ALREADY_EXISTS)
    {
        ErrorWords(ERROR_CANNOT_FIND_PHONEBOOK_ENTRY, Words, _countof(Words));
        Ask(Entry->hOwner, Entry->Name, Words, MB_ICONEXCLAMATION);
        return ERROR_CANNOT_FIND_PHONEBOOK_ENTRY;
    }
    Title = Say(IDS_PROPTITLE, Entry->Name);
    Page.hInstance = Sheet.hInstance = hDllInstance;
    Page.lParam = (LPARAM)&Me;
    if (PawRasGetKind(Entry->Phonebook, Entry->Name) == PAWVPN_WIREGUARD)
    {
        Page.pszTemplate = MAKEINTRESOURCEW(IDD_FILEENTRY);
        Page.pfnDlgProc = FileProc;
    }
    else
    {
        Page.pszTemplate = MAKEINTRESOURCEW(IDD_SERVERENTRY);
        Page.pfnDlgProc = ServerProc;
    }
    Sheet.dwFlags = PSH_PROPSHEETPAGE | PSH_NOAPPLYNOW | PSH_NOCONTEXTHELP | PSH_USEICONID;
    Sheet.hwndParent = Entry->hOwner;
    Sheet.pszIcon = MAKEINTRESOURCEW(IDI_CONNECTION);
    Sheet.pszCaption = Title;
    Sheet.nPages = 1;
    Sheet.ppsp = &Page;
    if (PropertySheetW(&Sheet) < 0)
        Me.Result = GetLastError();
    LocalFree(Title);
    if (Me.File)
        SecureZeroMemory(Me.File, Me.FileSize);
    free(Me.File);
    return Me.Result;
}
