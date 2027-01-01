/*
 * PROJECT:     PawOS Remote Access
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The phonebooks: rasphone.pbk, one for everybody and one for each user
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * They are .ini files with a section for each entry and lie where Windows has them. Passwords
 * and keys are not in there, the service keeps those.
 */

#include "rasapi32.h"

WINE_DEFAULT_DEBUG_CHANNEL(ras);

#define PBK_FOLDER L"\\Microsoft\\Network\\Connections\\Pbk"

static BOOL UsualPhonebook(BOOL Everyone, LPWSTR Path)
{
    if (FAILED(SHGetFolderPathW(NULL, Everyone ? CSIDL_COMMON_APPDATA : CSIDL_APPDATA, NULL, 0, Path)) ||
        lstrlenW(Path) + _countof(PBK_FOLDER) + 14 > MAX_PATH)
        return FALSE;
    lstrcatW(Path, PBK_FOLDER L"\\rasphone.pbk");
    return TRUE;
}

static BOOL IsEveryones(LPCWSTR Path)
{
    WCHAR Usual[MAX_PATH];

    return UsualPhonebook(TRUE, Usual) && !lstrcmpiW(Usual, Path);
}

/* The profile functions write Unicode only into files that begin as such */
static BOOL PrepareFile(LPCWSTR Path)
{
    static const WCHAR Mark = 0xFEFF;
    WCHAR Folder[MAX_PATH];
    HANDLE File;
    DWORD Size;
    LPWSTR Slash;

    lstrcpynW(Folder, Path, _countof(Folder));
    Slash = wcsrchr(Folder, L'\\');
    if (Slash)
    {
        *Slash = 0;
        SHCreateDirectoryExW(NULL, Folder, NULL);
    }
    File = CreateFileW(Path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_FILE_EXISTS;
    WriteFile(File, &Mark, sizeof(Mark), &Size, NULL);
    CloseHandle(File);
    return TRUE;
}

static LPWSTR ReadNames(LPCWSTR Path)
{
    DWORD Size = 4096, Got;
    LPWSTR Names;

    for (;;)
    {
        Names = malloc(Size * sizeof(WCHAR));
        if (!Names)
            return NULL;
        Names[0] = Names[1] = 0;
        Got = GetPrivateProfileSectionNamesW(Names, Size, Path);
        if (Got < Size - 2)
            return Names;
        free(Names);
        Size *= 4;
    }
}

static BOOL HasEntry(LPCWSTR Path, LPCWSTR Name)
{
    LPWSTR Names = ReadNames(Path), p;
    BOOL Found = FALSE;

    for (p = Names; p && *p && !Found; p += lstrlenW(p) + 1)
        Found = !lstrcmpiW(p, Name);
    free(Names);
    return Found;
}

static DWORD Fill(PENTRY Entry, LPCWSTR Path, LPCWSTR Name)
{
    if (lstrlenW(Path) >= MAX_PATH)
        return ERROR_CANNOT_OPEN_PHONEBOOK;
    lstrcpynW(Entry->Name, Name, _countof(Entry->Name));
    lstrcpyW(Entry->Phonebook, Path);
    Entry->Everyone = IsEveryones(Path);
    return ERROR_SUCCESS;
}

DWORD FindEntry(LPCWSTR Phonebook, LPCWSTR Name, PENTRY Entry)
{
    WCHAR Path[MAX_PATH];
    int i;

    if (!Name || !*Name || lstrlenW(Name) > RAS_MaxEntryName)
        return ERROR_CANNOT_FIND_PHONEBOOK_ENTRY;
    if (Phonebook && *Phonebook)
    {
        if (!HasEntry(Phonebook, Name))
            return GetFileAttributesW(Phonebook) == INVALID_FILE_ATTRIBUTES ? ERROR_CANNOT_OPEN_PHONEBOOK
                                                                            : ERROR_CANNOT_FIND_PHONEBOOK_ENTRY;
        return Fill(Entry, Phonebook, Name);
    }
    for (i = 0; i < 2; i++)
        if (UsualPhonebook(i == 0, Path) && HasEntry(Path, Name))
            return Fill(Entry, Path, Name);
    return ERROR_CANNOT_FIND_PHONEBOOK_ENTRY;
}

DWORD NewEntry(LPCWSTR Phonebook, LPCWSTR Name, PENTRY Entry)
{
    WCHAR Path[MAX_PATH];
    HANDLE File;
    int i;

    if (Phonebook && *Phonebook)
        return PrepareFile(Phonebook) ? Fill(Entry, Phonebook, Name) : ERROR_CANNOT_WRITE_PHONEBOOK;
    /* For everybody if this user may do that, else for themselves */
    for (i = 0; i < 2; i++)
    {
        if (!UsualPhonebook(i == 0, Path) || !PrepareFile(Path))
            continue;
        File = CreateFileW(Path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (File == INVALID_HANDLE_VALUE)
            continue;
        CloseHandle(File);
        return Fill(Entry, Path, Name);
    }
    return ERROR_CANNOT_WRITE_PHONEBOOK;
}

DWORD ListEntries(LPCWSTR Phonebook, PENTRY *Entries, DWORD *Count)
{
    WCHAR Path[MAX_PATH];
    LPWSTR Names, p;
    PENTRY More;
    BOOL Usual = !Phonebook || !*Phonebook;
    int i;

    *Entries = NULL;
    *Count = 0;
    for (i = 0; i < (Usual ? 2 : 1); i++)
    {
        if (Usual && !UsualPhonebook(i == 0, Path))
            continue;
        Names = ReadNames(Usual ? Path : Phonebook);
        for (p = Names; p && *p; p += lstrlenW(p) + 1)
        {
            if (lstrlenW(p) > RAS_MaxEntryName)
                continue;
            More = realloc(*Entries, (*Count + 1) * sizeof(**Entries));
            if (!More)
            {
                free(*Entries);
                free(Names);
                return ERROR_OUTOFMEMORY;
            }
            *Entries = More;
            if (Fill(&More[*Count], Usual ? Path : Phonebook, p) == ERROR_SUCCESS)
                ++*Count;
        }
        free(Names);
    }
    return ERROR_SUCCESS;
}

DWORD CheckName(LPCWSTR Name)
{
    DWORD Length, i;
    BOOL Letter = FALSE;

    if (!Name)
        return ERROR_INVALID_PARAMETER;
    Length = lstrlenW(Name);
    if (!Length || Length > RAS_MaxEntryName || Name[0] == L'.' || Name[0] == L' ' || Name[Length - 1] == L' ')
        return ERROR_INVALID_NAME;
    for (i = 0; i < Length; i++)
    {
        if (Name[i] < L' ' || wcschr(L"[]|<>?*\\/:\"", Name[i]))
            return ERROR_INVALID_NAME;
        if (Name[i] != L' ')
            Letter = TRUE;
    }
    return Letter ? ERROR_SUCCESS : ERROR_INVALID_NAME;
}

DWORD GetNumber(const ENTRY *Entry, LPCWSTR Key, DWORD Default)
{
    WCHAR Text[20];

    if (!GetPrivateProfileStringW(Entry->Name, Key, L"", Text, _countof(Text), Entry->Phonebook))
        return Default;
    return wcstoul(Text, NULL, 10);
}

BOOL SetNumber(const ENTRY *Entry, LPCWSTR Key, DWORD Value)
{
    WCHAR Text[20];

    wsprintfW(Text, L"%lu", Value);
    return SetText(Entry, Key, Text);
}

void GetText(const ENTRY *Entry, LPCWSTR Key, LPWSTR Text, DWORD Size)
{
    GetPrivateProfileStringW(Entry->Name, Key, L"", Text, Size, Entry->Phonebook);
}

BOOL SetText(const ENTRY *Entry, LPCWSTR Key, LPCWSTR Text)
{
    return WritePrivateProfileStringW(Entry->Name, Key, Text, Entry->Phonebook);
}

/* What RASENTRY has and Windows' name for it in the file */
#define N(Key, Field) { Key, FIELD_OFFSET(RASENTRYW, Field) }
static const struct { LPCWSTR Key; DWORD Offset; } Numbers[] =
{
    N(L"Type", dwType), N(L"VpnStrategy", dwVpnStrategy), N(L"DataEncryption", dwEncryptionType),
    N(L"CustomAuthKey", dwCustomAuthKey), N(L"IdleDisconnectSeconds", dwIdleDisconnectSeconds),
    N(L"RedialAttempts", dwRedialCount), N(L"RedialSeconds", dwRedialPause), N(L"DialMode", dwDialMode),
    N(L"CountryCode", dwCountryCode), N(L"CountryID", dwCountryID),
    N(L"PawOptions2", dwfOptions2),
};
#undef N

static const struct { LPCWSTR Key; DWORD Option; } Options[] =
{
    { L"IpPrioritizeRemote", RASEO_RemoteDefaultGateway },
    { L"IpHeaderCompression", RASEO_IpHeaderCompression },
    { L"SwCompression", RASEO_SwCompression },
    { L"AutoLogon", RASEO_UseLogonCredentials },
    { L"PreviewUserPw", RASEO_PreviewUserPw },
    { L"PreviewDomain", RASEO_PreviewDomain },
    { L"PreviewPhoneNumber", RASEO_PreviewPhoneNumber },
    { L"ShowDialingProgress", RASEO_ShowDialingProgress },
    { L"ShowMonitorIconInTaskBar", RASEO_ModemLights },
};

static RASIPADDR GetAddress(const ENTRY *Entry, LPCWSTR Key)
{
    RASIPADDR Address = { 0 };
    int Part[4];
    WCHAR Text[20];

    GetText(Entry, Key, Text, _countof(Text));
    if (swscanf(Text, L"%d.%d.%d.%d", &Part[0], &Part[1], &Part[2], &Part[3]) == 4)
    {
        Address.a = (BYTE)Part[0];
        Address.b = (BYTE)Part[1];
        Address.c = (BYTE)Part[2];
        Address.d = (BYTE)Part[3];
    }
    return Address;
}

static void SetAddress(const ENTRY *Entry, LPCWSTR Key, RASIPADDR Address)
{
    WCHAR Text[20];

    wsprintfW(Text, L"%u.%u.%u.%u", Address.a, Address.b, Address.c, Address.d);
    SetText(Entry, Key, Text);
}

DWORD ReadEntry(const ENTRY *Entry, RASENTRYW *Data)
{
    WCHAR Text[40];
    DWORD i;

    ZeroMemory(Data, sizeof(*Data));
    Data->dwSize = sizeof(*Data);
    Data->dwfOptions = GetNumber(Entry, L"PawOptions", 0);
    for (i = 0; i < _countof(Options); i++)
    {
        if (GetNumber(Entry, Options[i].Key, (Data->dwfOptions & Options[i].Option) != 0))
            Data->dwfOptions |= Options[i].Option;
        else
            Data->dwfOptions &= ~Options[i].Option;
    }
    for (i = 0; i < _countof(Numbers); i++)
        *(DWORD *)((BYTE *)Data + Numbers[i].Offset) = GetNumber(Entry, Numbers[i].Key, 0);
    if (!Data->dwType)
        Data->dwType = RASET_Vpn;
    Data->dwfNetProtocols = RASNP_Ip;
    Data->dwFramingProtocol = RASFP_Ppp;
    GetText(Entry, L"PhoneNumber", Data->szLocalPhoneNumber, _countof(Data->szLocalPhoneNumber));
    GetText(Entry, L"AreaCode", Data->szAreaCode, _countof(Data->szAreaCode));
    GetText(Entry, L"DEVICE", Data->szDeviceType, _countof(Data->szDeviceType));
    GetText(Entry, L"PreferredDevice", Data->szDeviceName, _countof(Data->szDeviceName));
    GetText(Entry, L"IpDnsSuffix", Data->szDnsSuffix, _countof(Data->szDnsSuffix));
    Data->ipaddr = GetAddress(Entry, L"IpAddress");
    Data->ipaddrDns = GetAddress(Entry, L"IpDnsAddress");
    Data->ipaddrDnsAlt = GetAddress(Entry, L"IpDns2Address");
    Data->ipaddrWins = GetAddress(Entry, L"IpWinsAddress");
    Data->ipaddrWinsAlt = GetAddress(Entry, L"IpWins2Address");
    if (!Data->szDeviceType[0])
        lstrcpyW(Data->szDeviceType, L"vpn");

    /* {xxxxxxxx-...}, but Windows writes the bytes one after the other */
    GetText(Entry, L"Guid", Text, _countof(Text));
    if (lstrlenW(Text) == 32)
    {
        for (i = 0; i < 16; i++)
        {
            WCHAR Two[3] = { Text[2 * i], Text[2 * i + 1], 0 };
            ((BYTE *)&Data->guidId)[i] = (BYTE)wcstoul(Two, NULL, 16);
        }
    }
    return ERROR_SUCCESS;
}

DWORD WriteEntry(const ENTRY *Entry, const RASENTRYW *Data)
{
    WCHAR Text[40];
    GUID Id = Data->guidId;
    DWORD i;

    if (!SetNumber(Entry, L"Encoding", 1))
        return ERROR_CANNOT_WRITE_PHONEBOOK;
    SetNumber(Entry, L"PawOptions", Data->dwfOptions);
    for (i = 0; i < _countof(Options); i++)
        SetNumber(Entry, Options[i].Key, (Data->dwfOptions & Options[i].Option) != 0);
    for (i = 0; i < _countof(Numbers); i++)
        SetNumber(Entry, Numbers[i].Key, *(const DWORD *)((const BYTE *)Data + Numbers[i].Offset));
    SetText(Entry, L"PhoneNumber", Data->szLocalPhoneNumber);
    SetText(Entry, L"AreaCode", Data->szAreaCode);
    SetText(Entry, L"DEVICE", Data->szDeviceType);
    SetText(Entry, L"PreferredDevice", Data->szDeviceName);
    SetText(Entry, L"IpDnsSuffix", Data->szDnsSuffix);
    SetAddress(Entry, L"IpAddress", Data->ipaddr);
    SetAddress(Entry, L"IpDnsAddress", Data->ipaddrDns);
    SetAddress(Entry, L"IpDns2Address", Data->ipaddrDnsAlt);
    SetAddress(Entry, L"IpWinsAddress", Data->ipaddrWins);
    SetAddress(Entry, L"IpWins2Address", Data->ipaddrWinsAlt);

    GetText(Entry, L"Guid", Text, _countof(Text));
    if (lstrlenW(Text) != 32)
    {
        if (!Id.Data1)
            CoCreateGuid(&Id);
        for (i = 0; i < 16; i++)
            wsprintfW(Text + 2 * i, L"%02X", ((BYTE *)&Id)[i]);
        SetText(Entry, L"Guid", Text);
    }
    return ERROR_SUCCESS;
}

DWORD RemoveEntry(const ENTRY *Entry)
{
    KeepSecret(Entry->Name, Entry->Everyone, NULL, 0);
    return WritePrivateProfileStringW(Entry->Name, NULL, NULL, Entry->Phonebook) ? ERROR_SUCCESS
                                                                                 : ERROR_CANNOT_WRITE_PHONEBOOK;
}

DWORD RenameEntry(const ENTRY *Entry, LPCWSTR NewName)
{
    PPAWVPN_REQUEST Request;
    PPAWVPN_ANSWER Answer;
    DWORD Error, Size = 65536;
    LPWSTR All = malloc(Size * sizeof(WCHAR));

    if (!All)
        return ERROR_OUTOFMEMORY;
    GetPrivateProfileSectionW(Entry->Name, All, Size, Entry->Phonebook);

    /* First what's secret: if that fails, everything is as it was */
    Request = calloc(1, sizeof(*Request));
    Answer = calloc(1, sizeof(*Answer));
    Error = ERROR_OUTOFMEMORY;
    if (Request && Answer)
    {
        Request->Command = PAWVPN_RENAME;
        Request->Flags = Entry->Everyone ? PAWVPN_EVERYONE : 0;
        lstrcpynW(Request->Entry, Entry->Name, _countof(Request->Entry));
        lstrcpynW(Request->Server, NewName, _countof(Request->Server));
        Error = AskService(Request, Answer, TRUE);
    }
    free(Request);
    free(Answer);
    if (Error == ERROR_SUCCESS)
    {
        /* Only another way to write it? Then the old section has to go first */
        if (!lstrcmpiW(Entry->Name, NewName))
            WritePrivateProfileStringW(Entry->Name, NULL, NULL, Entry->Phonebook);
        if (!WritePrivateProfileSectionW(NewName, All, Entry->Phonebook))
            Error = ERROR_CANNOT_WRITE_PHONEBOOK;
        else if (lstrcmpiW(Entry->Name, NewName))
            WritePrivateProfileStringW(Entry->Name, NULL, NULL, Entry->Phonebook);
    }
    free(All);
    return Error;
}

DWORD EntryKind(const ENTRY *Entry)
{
    WCHAR Device[RAS_MaxDeviceName + 1];

    GetText(Entry, L"PreferredDevice", Device, _countof(Device));
    if (!lstrcmpiW(Device, DEVICE_WIREGUARD))
        return PAWVPN_WIREGUARD;
    if (GetNumber(Entry, L"Type", RASET_Vpn) != RASET_Vpn)
        return 0;
    switch (GetNumber(Entry, L"VpnStrategy", VS_Default))
    {
        case VS_Default:
        case VS_SstpFirst:
        case VS_Ikev2First:
            return PAWVPN_AUTOMATIC;
        case VS_SstpOnly:
            return PAWVPN_SSTP;
        case VS_Ikev2Only:
            return PAWVPN_IKEV2;
    }
    /* PPTP has been broken for years and isn't offered, L2TP is still missing */
    return 0;
}
