/*
 * PROJECT:     PawOS Remote Access windows
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The New Connection Wizard
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "rasdlg.h"

typedef struct
{
    PENTRYREF Entry;
    WCHAR Path[MAX_PATH];
    LPSTR File;
    DWORD FileSize;
    WG_CONF Conf;
    WCHAR Server[RAS_MaxPhoneNumber + 1];
    BOOL ByName;                /* a server and a password instead of a file */
    BOOL Internet, Everyone, Shortcut, Connect, Made;
} WIZARD;

/* The usual phonebook for everyone. "NULL" finds connections in both, but makes them there */
static LPCWSTR Book(WIZARD *Me, LPWSTR Buffer, DWORD Size)
{
    if (Me->Entry->Phonebook)
        return Me->Entry->Phonebook;
    if (Me->Everyone)
        return NULL;
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_APPDATA | CSIDL_FLAG_CREATE, NULL, 0, Buffer)))
        return NULL;
    lstrcatW(Buffer, L"\\Microsoft\\Network\\Connections\\Pbk\\rasphone.pbk");
    return Buffer;
}

static BOOL GoodName(LPCWSTR Name)
{
    LPCWSTR p;

    if (!*Name || *Name == L'.')
        return FALSE;
    for (p = Name; *p; p++)
        if (*p < L' ' || wcschr(L"\\/:*?<>|\"[]", *p))
            return FALSE;
    return TRUE;
}

/* On the desktop of the one who uses the wizard */
void MakeShortcut(LPCWSTR Name, LPCWSTR Phonebook)
{
    WCHAR Path[MAX_PATH], Program[MAX_PATH], Arguments[MAX_PATH + RAS_MaxEntryName + 32];
    IShellLinkW *Link;
    IPersistFile *File;
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    if (SUCCEEDED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&Link)))
    {
        GetSystemDirectoryW(Program, _countof(Program));
        PathAppendW(Program, L"rasphone.exe");
        if (Phonebook)
            _snwprintf(Arguments, _countof(Arguments), L"-f \"%ls\" -d \"%ls\"", Phonebook, Name);
        else
            _snwprintf(Arguments, _countof(Arguments), L"-d \"%ls\"", Name);
        IShellLinkW_SetPath(Link, Program);
        IShellLinkW_SetArguments(Link, Arguments);
        IShellLinkW_SetDescription(Link, Name);
        GetModuleFileNameW(hDllInstance, Program, _countof(Program));
        IShellLinkW_SetIconLocation(Link, Program, -IDI_CONNECTION);
        if (SUCCEEDED(IShellLinkW_QueryInterface(Link, &IID_IPersistFile, (void **)&File)))
        {
            if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_DESKTOPDIRECTORY, NULL, 0, Path)) &&
                lstrlenW(Path) + lstrlenW(Name) + 6 < MAX_PATH)
            {
                PathAppendW(Path, Name);
                lstrcatW(Path, L".lnk");
                IPersistFile_Save(File, Path, TRUE);
                SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW, Path, NULL);
            }
            IPersistFile_Release(File);
        }
        IShellLinkW_Release(Link);
    }
    if (SUCCEEDED(hr))
        CoUninitialize();
}

static DWORD MakeByName(LPCWSTR Phonebook, LPCWSTR Name, LPCWSTR Server)
{
    RASENTRYW *Data = calloc(1, sizeof(*Data));
    DWORD Error;

    if (!Data)
        return ERROR_OUTOFMEMORY;
    Data->dwSize = sizeof(*Data);
    Data->dwfOptions = RASEO_RemoteDefaultGateway | RASEO_ModemLights | RASEO_ShowDialingProgress |
                       RASEO_PreviewUserPw | RASEO_PreviewDomain | RASEO_RequireDataEncryption |
                       RASEO_RequireMsEncryptedPw;
    Data->dwfNetProtocols = RASNP_Ip;
    Data->dwFramingProtocol = RASFP_Ppp;
    Data->dwType = RASET_Vpn;
    Data->dwVpnStrategy = VS_Default;   /* PawOS finds out if it's IKEv2 or SSTP */
    lstrcpyW(Data->szDeviceType, RASDT_Vpn);
    lstrcpyW(Data->szDeviceName, L"WAN Miniport (IKEv2)");
    lstrcpynW(Data->szLocalPhoneNumber, Server, _countof(Data->szLocalPhoneNumber));
    Error = RasSetEntryPropertiesW(Phonebook, Name, Data, sizeof(*Data), NULL, 0);
    free(Data);
    return Error;
}

static BOOL Finish(HWND hDlg, WIZARD *Me)
{
    WCHAR Buffer[MAX_PATH + 64], Words[512];
    LPCWSTR Phonebook = Book(Me, Buffer, _countof(Buffer));
    DWORD Error;
    LPWSTR Text;

    if (Me->Internet)
    {
        if (IsDlgButtonChecked(hDlg, IDC_CONNECTNOW))
            ShellExecuteW(NULL, NULL, L"wlanui.exe", NULL, NULL, SW_SHOWNORMAL);
        return TRUE;
    }
    if (Me->ByName)
        Error = MakeByName(Phonebook, Me->Entry->Name, Me->Server);
    else
        Error = PawRasSetWireGuard(Phonebook, Me->Entry->Name, Me->File, Me->FileSize);
    if (Error != ERROR_SUCCESS)
    {
        ErrorWords(Error, Words, _countof(Words));
        Text = Say(IDS_NOTSAVED, Words);
        Ask(GetParent(hDlg), NULL, Text, MB_ICONEXCLAMATION);
        LocalFree(Text);
        return FALSE;
    }
    Me->Made = TRUE;
    Me->Connect = IsDlgButtonChecked(hDlg, IDC_CONNECTNOW);
    if (IsDlgButtonChecked(hDlg, IDC_SHORTCUT))
        MakeShortcut(Me->Entry->Name, Phonebook);
    TellShell();
    return TRUE;
}

/* What the file's name suggests: "Home.conf" is "Home" */
static void Suggest(WIZARD *Me)
{
    WCHAR Name[MAX_PATH];

    if (Me->Entry->Name[0])
        return;
    if (Me->ByName)
    {
        lstrcpynW(Me->Entry->Name, Me->Server, _countof(Me->Entry->Name));
        if (wcschr(Me->Entry->Name, L':'))
            *wcschr(Me->Entry->Name, L':') = 0;
        return;
    }
    lstrcpynW(Name, PathFindFileNameW(Me->Path), _countof(Name));
    PathRemoveExtensionW(Name);
    if (GoodName(Name))
        lstrcpynW(Me->Entry->Name, Name, _countof(Me->Entry->Name));
    else
        LoadStringW(hDllInstance, IDS_DEFAULTNAME, Me->Entry->Name, _countof(Me->Entry->Name));
}

static void Arrive(HWND hDlg, WIZARD *Me, UINT Page)
{
    WCHAR Words[600];
    DWORD Buttons = PSWIZB_BACK | PSWIZB_NEXT;

    switch (Page)
    {
        case IDD_WELCOME:
            Buttons = PSWIZB_NEXT;
            break;
        case IDD_WHAT:
            CheckRadioButton(hDlg, IDC_CHOICE1, IDC_CHOICE2, Me->Internet ? IDC_CHOICE1 : IDC_CHOICE2);
            break;
        case IDD_INTERNET:
            Buttons = PSWIZB_BACK | PSWIZB_FINISH;
            break;
        case IDD_HOW:
            CheckRadioButton(hDlg, IDC_CHOICE1, IDC_CHOICE2, Me->ByName ? IDC_CHOICE2 : IDC_CHOICE1);
            break;
        case IDD_SERVER:
            PostMessageW(hDlg, WM_NEXTDLGCTL, (WPARAM)GetDlgItem(hDlg, IDC_SERVER), TRUE);
            break;
        case IDD_FILE:
            if (!Me->File)
                Buttons = PSWIZB_BACK;
            break;
        case IDD_NAME:
            Suggest(Me);
            SetDlgItemTextW(hDlg, IDC_NAME, Me->Entry->Name);
            PostMessageW(hDlg, WM_NEXTDLGCTL, (WPARAM)GetDlgItem(hDlg, IDC_NAME), TRUE);
            break;
        case IDD_WHO:
            CheckRadioButton(hDlg, IDC_CHOICE1, IDC_CHOICE2, Me->Everyone ? IDC_CHOICE1 : IDC_CHOICE2);
            break;
        case IDD_DONE:
            if (Me->ByName)
                SetSaid(hDlg, IDC_TEXT, IDS_ALLTHROUGH, Me->Server, NULL);
            else
            {
                DescribeFile(&Me->Conf, Words, _countof(Words));
                SetDlgItemTextW(hDlg, IDC_TEXT, Words);
            }
            Buttons = PSWIZB_BACK | PSWIZB_FINISH;
            break;
    }
    PropSheet_SetWizButtons(GetParent(hDlg), Buttons);
}

/* Where Next leads, 0: the page that follows, -1: nowhere */
static LONG_PTR Leave(HWND hDlg, WIZARD *Me, UINT Page)
{
    WCHAR Name[RAS_MaxEntryName + 1];
    LPWSTR Text;

    switch (Page)
    {
        case IDD_WHAT:
            Me->Internet = IsDlgButtonChecked(hDlg, IDC_CHOICE1);
            return Me->Internet ? IDD_INTERNET : IDD_HOW;

        case IDD_HOW:
        {
            BOOL ByName = IsDlgButtonChecked(hDlg, IDC_CHOICE2);

            if (ByName != Me->ByName)
                Me->Entry->Name[0] = 0;
            Me->ByName = ByName;
            return ByName ? IDD_SERVER : IDD_FILE;
        }

        case IDD_SERVER:
        {
            WCHAR Old[_countof(Me->Server)];

            lstrcpyW(Old, Me->Server);
            GetDlgItemTextW(hDlg, IDC_SERVER, Me->Server, _countof(Me->Server));
            StrTrimW(Me->Server, L" \t/");
            if (!StrCmpNIW(Me->Server, L"https://", 8))
                memmove(Me->Server, Me->Server + 8, (lstrlenW(Me->Server + 8) + 1) * sizeof(WCHAR));
            if (!Me->Server[0] || wcspbrk(Me->Server, L" /\\@"))
            {
                Text = Say(IDS_NOSERVER);
                Ask(GetParent(hDlg), NULL, Text, MB_ICONINFORMATION);
                LocalFree(Text);
                SetFocus(GetDlgItem(hDlg, IDC_SERVER));
                return -1;
            }
            if (lstrcmpiW(Old, Me->Server))
                Me->Entry->Name[0] = 0;
            return IDD_NAME;
        }

        case IDD_FILE:
            return Me->File ? IDD_NAME : -1;

        case IDD_NAME:
            GetDlgItemTextW(hDlg, IDC_NAME, Name, _countof(Name));
            StrTrimW(Name, L" \t");
            Text = NULL;
            if (!GoodName(Name))
                Text = Say(IDS_BADNAME);
            else if (RasValidateEntryNameW(Me->Entry->Phonebook, Name) == ERROR_ALREADY_EXISTS)
                Text = Say(IDS_NAMETAKEN, Name);
            if (Text)
            {
                Ask(GetParent(hDlg), NULL, Text, MB_ICONINFORMATION);
                LocalFree(Text);
                SetFocus(GetDlgItem(hDlg, IDC_NAME));
                return -1;
            }
            lstrcpyW(Me->Entry->Name, Name);
            return Me->Entry->Phonebook ? IDD_DONE : 0;     /* the program has chosen whose it is */

        case IDD_WHO:
            Me->Everyone = IsDlgButtonChecked(hDlg, IDC_CHOICE1);
            return 0;
    }
    return 0;
}

static LONG_PTR GoBack(WIZARD *Me, UINT Page)
{
    if (Page == IDD_HOW)
        return IDD_WHAT;
    if (Page == IDD_FILE || Page == IDD_SERVER)
        return IDD_HOW;
    if (Page == IDD_NAME)
        return Me->ByName ? IDD_SERVER : IDD_FILE;
    if (Page == IDD_DONE && Me->Entry->Phonebook)
        return IDD_NAME;
    return 0;
}

static INT_PTR CALLBACK PageProc(HWND hDlg, UINT Message, WPARAM wParam, LPARAM lParam)
{
    PROPSHEETPAGEW *Page = (PROPSHEETPAGEW *)lParam;
    WIZARD *Me = (WIZARD *)GetWindowLongPtrW(hDlg, DWLP_USER);
    UINT Id = (UINT)(ULONG_PTR)GetPropW(hDlg, L"Page");
    LONG_PTR Result = 0;
    WCHAR Words[600];

    switch (Message)
    {
        case WM_INITDIALOG:
            Me = (WIZARD *)Page->lParam;
            Id = (UINT)(ULONG_PTR)Page->pszTemplate;
            SetWindowLongPtrW(hDlg, DWLP_USER, (LONG_PTR)Me);
            SetPropW(hDlg, L"Page", (HANDLE)(ULONG_PTR)Id);
            Bold(hDlg, IDC_TITLE);
            if (Id == IDD_WELCOME)
                Place(GetParent(hDlg), Me->Entry->hOwner);
            else if (Id == IDD_NAME)
                SendDlgItemMessageW(hDlg, IDC_NAME, EM_LIMITTEXT, RAS_MaxEntryName, 0);
            else if (Id == IDD_SERVER)
                SendDlgItemMessageW(hDlg, IDC_SERVER, EM_LIMITTEXT, RAS_MaxPhoneNumber, 0);
            else if (Id == IDD_WHO)
                EnableWindow(GetDlgItem(hDlg, IDC_CHOICE1), IsUserAnAdmin());
            else if (Id == IDD_DONE)
                CheckDlgButton(hDlg, IDC_CONNECTNOW, BST_CHECKED);
            return TRUE;

        case WM_COMMAND:
            if (Id == IDD_FILE && LOWORD(wParam) == IDC_BROWSE)
            {
                WIZARD *New = calloc(1, sizeof(*New));

                if (!New)
                    return TRUE;
                New->File = ChooseFile(GetParent(hDlg), &New->FileSize, &New->Conf, New->Path, _countof(New->Path));
                if (New->File)
                {
                    if (Me->File)
                        SecureZeroMemory(Me->File, Me->FileSize);
                    free(Me->File);
                    Me->File = New->File;
                    Me->FileSize = New->FileSize;
                    Me->Conf = New->Conf;
                    lstrcpyW(Me->Path, New->Path);
                    Me->Entry->Name[0] = 0;
                    SetDlgItemTextW(hDlg, IDC_FILE, Me->Path);
                    DescribeFile(&Me->Conf, Words, _countof(Words));
                    SetDlgItemTextW(hDlg, IDC_TEXT, Words);
                    PropSheet_SetWizButtons(GetParent(hDlg), PSWIZB_BACK | PSWIZB_NEXT);
                }
                SecureZeroMemory(New, sizeof(*New));
                free(New);
            }
            return TRUE;

        case WM_NOTIFY:
            switch (((NMHDR *)lParam)->code)
            {
                case PSN_SETACTIVE:
                    Arrive(hDlg, Me, Id);
                    break;
                case PSN_WIZNEXT:
                    Result = Leave(hDlg, Me, Id);
                    break;
                case PSN_WIZBACK:
                    Result = GoBack(Me, Id);
                    break;
                case PSN_WIZFINISH:
                    Result = !Finish(hDlg, Me);
                    break;
                default:
                    return FALSE;
            }
            SetWindowLongPtrW(hDlg, DWLP_MSGRESULT, Result);
            return TRUE;

        case WM_DESTROY:
            RemovePropW(hDlg, L"Page");
            Unbold(hDlg, IDC_TITLE);
            break;
    }
    return FALSE;
}

DWORD Wizard(PENTRYREF Entry)
{
    static const UINT Ids[] = { IDD_WELCOME, IDD_WHAT, IDD_INTERNET, IDD_HOW, IDD_FILE, IDD_SERVER, IDD_NAME, IDD_WHO, IDD_DONE };
    PROPSHEETPAGEW Page = { sizeof(Page) };
    PROPSHEETHEADERW Sheet = { sizeof(Sheet) };
    HPROPSHEETPAGE Pages[_countof(Ids)];
    WIZARD *Me = calloc(1, sizeof(*Me));
    DWORD Error = ERROR_CANCELLED, i;

    if (!Me)
        return ERROR_OUTOFMEMORY;
    Me->Entry = Entry;
    Me->Everyone = IsUserAnAdmin();
    Page.hInstance = Sheet.hInstance = hDllInstance;
    Page.lParam = (LPARAM)Me;
    Page.pfnDlgProc = PageProc;
    for (i = 0; i < _countof(Ids); i++)
    {
        Page.pszTemplate = MAKEINTRESOURCEW(Ids[i]);
        Pages[i] = CreatePropertySheetPageW(&Page);
    }
    Sheet.dwFlags = PSH_WIZARD | PSH_USEICONID;
    Sheet.hwndParent = Entry->hOwner;
    Sheet.pszIcon = MAKEINTRESOURCEW(IDI_CONNECTION);
    Sheet.nPages = _countof(Ids);
    Sheet.phpage = Pages;
    if (PropertySheetW(&Sheet) < 0)
        Error = GetLastError();
    if (Me->Made)
        Error = ERROR_SUCCESS;
    if (Me->File)
        SecureZeroMemory(Me->File, Me->FileSize);
    free(Me->File);
    if (Me->Made && Me->Connect)
    {
        WCHAR Buffer[MAX_PATH + 64];
        ENTRYREF Copy = *Entry;

        Copy.Phonebook = Book(Me, Buffer, _countof(Buffer));
        DialWindow(&Copy, NULL);
    }
    SecureZeroMemory(Me, sizeof(*Me));
    free(Me);
    return Error;
}
