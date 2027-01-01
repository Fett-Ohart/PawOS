/*
 * PROJECT:     PawOS app packages
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The list of packages on this PC, in the registry keys Windows uses for it
 */
#include "appx.h"

#define PACKAGES_KEY L"SOFTWARE\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppModel\\PackageRepository\\Packages"
#define PROVISIONED_KEY L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Appx\\AppxAllUserStore\\Applications"

CStringW PackageRecord::PublisherId() const
{
    return FullName.Mid(FullName.ReverseFind('_') + 1);
}

CStringW PackageRecord::FamilyName() const
{
    return Name + L"_" + PublisherId();
}

CStringW PackagesFolder()
{
    WCHAR Path[MAX_PATH];
    DWORD Size = sizeof(Path);
    /* 32-bit programs must get the 64-bit folder too */
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion", L"ProgramW6432Dir",
                     RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, NULL, Path, &Size) != ERROR_SUCCESS &&
        !GetEnvironmentVariableW(L"ProgramW6432", Path, _countof(Path)) &&
        !GetEnvironmentVariableW(L"ProgramFiles", Path, _countof(Path)))
        return L"";
    return CStringW(Path) + L"\\WindowsApps";
}

HKEY OpenPackages(REGSAM Access)
{
    HKEY Key = NULL;
    if (Access & KEY_SET_VALUE)
        RegCreateKeyExW(HKEY_LOCAL_MACHINE, PACKAGES_KEY, 0, NULL, 0, Access | KEY_WOW64_64KEY, NULL, &Key, NULL);
    else
        RegOpenKeyExW(HKEY_LOCAL_MACHINE, PACKAGES_KEY, 0, Access | KEY_WOW64_64KEY, &Key);
    return Key;
}

static CStringW GetText(CRegKey &Key, LPCWSTR Name)
{
    WCHAR Text[2048];
    ULONG Length = _countof(Text);
    return Key.QueryStringValue(Name, Text, &Length) == ERROR_SUCCESS ? Text : L"";
}

BOOL LoadPackage(LPCWSTR FullName, PackageRecord &Out)
{
    CRegKey List, Key;
    DWORD Value = 0;

    if (!*FullName || wcschr(FullName, '\\'))
        return FALSE;
    List.Attach(OpenPackages(KEY_READ));
    if (!List || Key.Open(List, FullName, KEY_READ | KEY_WOW64_64KEY) != ERROR_SUCCESS)
        return FALSE;
    Out.FullName = FullName;
    Out.Path = GetText(Key, L"Path");
    Out.Publisher = GetText(Key, L"Publisher");
    Out.DisplayName = GetText(Key, L"DisplayName");
    Out.PublisherName = GetText(Key, L"PublisherDisplayName");
    Out.Description = GetText(Key, L"Description");
    Out.Logo = GetText(Key, L"Logo");
    Out.BundleName = GetText(Key, L"Bundle");
    Out.Flags = Key.QueryDWORDValue(L"PackageType", Value) ? 0 : Value;
    Out.SignatureKind = Key.QueryDWORDValue(L"SignatureKind", Value) ? 0 : Value;
    Out.Registered = !Key.QueryDWORDValue(L"Registered", Value) && Value;
    ULONGLONG Time = 0;
    Out.InstallTime = Key.QueryQWORDValue(L"InstallTime", Time) ? 0 : Time;

    /* Name_1.2.3.4_x64_resource_publisher */
    int At = 0;
    Out.Name = Out.FullName.Tokenize(L"_", At);
    Out.Version = At < 0 ? 0 : ParseVersion(Out.FullName.Tokenize(L"_", At));
    CStringW Arch = At < 0 ? L"" : Out.FullName.Tokenize(L"_", At);
    Out.Arch = Arch == L"x64" ? PROCESSOR_ARCHITECTURE_AMD64 : Arch == L"x86" ? PROCESSOR_ARCHITECTURE_INTEL : PROCESSOR_ARCHITECTURE_NEUTRAL;
    return !Out.Path.IsEmpty();
}

HRESULT SavePackage(const PackageRecord &Record)
{
    CRegKey List, Key;
    LONG Error;

    List.Attach(OpenPackages(KEY_ALL_ACCESS));
    if (!List)
        return E_ACCESSDENIED;
    if ((Error = Key.Create(List, Record.FullName, NULL, 0, KEY_ALL_ACCESS | KEY_WOW64_64KEY)) != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Error);
    Key.SetStringValue(L"Publisher", Record.Publisher);
    Key.SetStringValue(L"DisplayName", Record.DisplayName);
    Key.SetStringValue(L"PublisherDisplayName", Record.PublisherName);
    Key.SetStringValue(L"Description", Record.Description);
    Key.SetStringValue(L"Logo", Record.Logo);
    Key.SetStringValue(L"Bundle", Record.BundleName);
    Key.SetDWORDValue(L"PackageType", Record.Flags);
    Key.SetDWORDValue(L"SignatureKind", Record.SignatureKind);
    Key.SetDWORDValue(L"Registered", Record.Registered);
    Key.SetQWORDValue(L"InstallTime", Record.InstallTime);
    return HRESULT_FROM_WIN32(Key.SetStringValue(L"Path", Record.Path));
}

void ForgetPackage(LPCWSTR FullName)
{
    CRegKey List;
    if (!*FullName)
        return;
    List.Attach(OpenPackages(KEY_ALL_ACCESS));
    if (List)
        List.RecurseDeleteKey(FullName);
    if (List.Open(HKEY_LOCAL_MACHINE, PROVISIONED_KEY, KEY_ALL_ACCESS | KEY_WOW64_64KEY) == ERROR_SUCCESS)
        List.RecurseDeleteKey(FullName);
}

static void ListKey(HKEY Root, CArray<PackageRecord> &Out)
{
    WCHAR Name[256];
    DWORD Length;
    for (DWORD i = 0; Length = _countof(Name), !RegEnumKeyExW(Root, i, Name, &Length, NULL, NULL, NULL, NULL); i++)
    {
        PackageRecord Record;
        if (LoadPackage(Name, Record))
            Out.Add(Record);
    }
}

void ListPackages(CArray<PackageRecord> &List)
{
    CRegKey Key;
    List.RemoveAll();
    Key.Attach(OpenPackages(KEY_READ));
    if (Key)
        ListKey(Key, List);
}

void ListProvisioned(CArray<PackageRecord> &List)
{
    CRegKey Key;
    List.RemoveAll();
    if (Key.Open(HKEY_LOCAL_MACHINE, PROVISIONED_KEY, KEY_READ | KEY_WOW64_64KEY) == ERROR_SUCCESS)
        ListKey(Key, List);
}

/* "Provisioned" is Windows' word for: everybody who uses this PC gets it */
HRESULT SetProvisioned(LPCWSTR FamilyName, BOOL On)
{
    CArray<PackageRecord> List;
    CRegKey Root;
    BOOL Any = FALSE;
    LONG Error = Root.Create(HKEY_LOCAL_MACHINE, PROVISIONED_KEY, NULL, 0, KEY_ALL_ACCESS | KEY_WOW64_64KEY);

    if (Error)
        return HRESULT_FROM_WIN32(Error);
    ListPackages(List);
    for (size_t i = 0; i < List.GetCount(); i++)
    {
        if (List[i].FamilyName().CompareNoCase(FamilyName))
            continue;
        if (!On)
        {
            if (Root.RecurseDeleteKey(List[i].FullName) == ERROR_SUCCESS)
                Any = TRUE;
            continue;
        }
        /* A package out of a bundle is listed by its bundle */
        if (!List[i].BundleName.IsEmpty())
            continue;
        CRegKey Key;
        if (Key.Create(Root, List[i].FullName, NULL, 0, KEY_ALL_ACCESS | KEY_WOW64_64KEY) == ERROR_SUCCESS)
        {
            Key.SetStringValue(L"Path", List[i].Path + ((List[i].Flags & PKG_BUNDLE) ? L"\\AppxMetadata\\AppxBundleManifest.xml" : L"\\AppxManifest.xml"));
            Any = TRUE;
        }
    }
    return Any ? S_OK : DEP_E_NOT_FOUND;
}
