/*
 * PROJECT:     PawOS app packages
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Installing, updating and removing packages
 *
 * Windows has a service for this. Here the program that asks does the work itself, so it needs the rights of
 * an administrator, and a package is installed for everybody on the PC.
 * Programs out of a package run like any other program: they get no identity, no closed-off registry and no
 * private folder. Apps that only run inside Windows' own app system are turned away before anything is copied.
 */
#include "appx.h"

WINE_DEFAULT_DEBUG_CHANNEL(appx);

#define UNINSTALL_KEY L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\"
#define APP_PATHS_KEY L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\"

/* The newest Windows that programs take PawOS for */
#define OS_VERSION (((UINT64)10 << 48) | ((UINT64)19045 << 16) | 0xffff)

class CDeploy
{
public:
    CDeploy(JobResult &Result, JobProgress Progress, void *Context, BOOL AnyVersion)
        : Result(Result), Progress(Progress), Context(Context), AnyVersion(AnyVersion), Total(1), Done(0), Last(0) {}
    HRESULT Fail(HRESULT hr, LPCWSTR Text, ...);
    HRESULT Stage(LPCWSTR Source, const CStringList &Dependencies, CStringW &FullName);
    HRESULT StageFile(LPCWSTR Path, const Manifest *Bundle, CStringW &FullName);
    HRESULT Register(LPCWSTR FullName);
    HRESULT Unregister(PackageRecord &Record);
    HRESULT Remove(LPCWSTR FullName);
    HRESULT RegisterFamily(LPCWSTR Family);
    void Step(DWORD Bytes)
    {
        Done += Bytes;
        UINT32 Percent = (UINT32)min((UINT64)95, Done * 95 / Total);
        if (Percent != Last && Progress)
            Progress(Context, Last = Percent);
    }

private:
    HRESULT StageDependencies(const Manifest &m, const CStringList &Dependencies);
    JobResult &Result;
    JobProgress Progress;
    void *Context;
    BOOL AnyVersion;
    UINT64 Total, Done;
    UINT32 Last;
};

HRESULT CDeploy::Fail(HRESULT hr, LPCWSTR Text, ...)
{
    va_list Args;
    va_start(Args, Text);
    Result.Text.FormatV(Text, Args);
    va_end(Args);
    ERR("%08lx %s\n", hr, debugstr_w(Result.Text));
    return Result.hr = hr;
}

static void DeleteTree(CStringW Path)
{
    WIN32_FIND_DATAW Found;
    HANDLE Find = FindFirstFileW(Path + L"\\*", &Found);
    if (Find != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (!wcscmp(Found.cFileName, L".") || !wcscmp(Found.cFileName, L".."))
                continue;
            CStringW One = Path + L"\\" + Found.cFileName;
            if ((Found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(Found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                DeleteTree(One);
            else if (Found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                RemoveDirectoryW(One);
            else
            {
                if (Found.dwFileAttributes & FILE_ATTRIBUTE_READONLY)
                    SetFileAttributesW(One, FILE_ATTRIBUTE_NORMAL);
                if (!DeleteFileW(One))
                    MoveFileExW(One, NULL, MOVEFILE_DELAY_UNTIL_REBOOT);    /* Still running */
            }
        } while (FindNextFileW(Find, &Found));
        FindClose(Find);
    }
    if (!RemoveDirectoryW(Path) && GetLastError() == ERROR_DIR_NOT_EMPTY)
        MoveFileExW(Path, NULL, MOVEFILE_DELAY_UNTIL_REBOOT);
}

/* ---- the block map: a hash for every 64 KB ---- */
#define BLOCK 65536

class CheckedFile : public ZipSink
{
public:
    CheckedFile(const CXml *Map, ALG_ID Algorithm, CDeploy *Deploy)
        : Map(Map), Algorithm(Algorithm), Deploy(Deploy), File(INVALID_HANDLE_VALUE), Used(0), Next(0) { Buffer.SetCount(BLOCK); }
    ~CheckedFile() { if (File != INVALID_HANDLE_VALUE) CloseHandle(File); }

    HRESULT Open(LPCWSTR Path)
    {
        File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        return File == INVALID_HANDLE_VALUE ? HRESULT_FROM_WIN32(GetLastError()) : S_OK;
    }
    HRESULT Write(const BYTE *Data, DWORD Size)
    {
        while (Size)
        {
            DWORD Part = min(Size, BLOCK - Used);
            memcpy(Buffer.GetData() + Used, Data, Part);
            Used += Part;
            Data += Part;
            Size -= Part;
            HRESULT hr;
            if (Used == BLOCK && FAILED(hr = Flush()))
                return hr;
        }
        return S_OK;
    }
    HRESULT Flush()
    {
        BYTE Hash[64], Expected[64];
        DWORD HashSize = sizeof(Hash), ExpectedSize = sizeof(Expected), Written;

        if (!Used)
            return S_OK;
        while (Next < Map->Children.GetCount() && Map->Children[Next]->Name != L"Block")
            Next++;
        if (Next >= Map->Children.GetCount())
            return TRUST_E_DIGEST;
        if (FAILED(HashData(Algorithm, Buffer.GetData(), Used, Hash, &HashSize)) ||
            !CryptStringToBinaryW(Map->Children[Next]->Attr(L"Hash"), 0, CRYPT_STRING_BASE64, Expected, &ExpectedSize, NULL, NULL) ||
            HashSize != ExpectedSize || memcmp(Hash, Expected, HashSize))
            return TRUST_E_DIGEST;
        Next++;
        if (File != INVALID_HANDLE_VALUE && (!WriteFile(File, Buffer.GetData(), Used, &Written, NULL) || Written != Used))
            return HRESULT_FROM_WIN32(GetLastError());
        if (Deploy)
            Deploy->Step(Used);
        Used = 0;
        return S_OK;
    }
    HRESULT Finish()
    {
        HRESULT hr = Flush();
        if (FAILED(hr))
            return hr;
        for (; Next < Map->Children.GetCount(); Next++)
            if (Map->Children[Next]->Name == L"Block")
                return TRUST_E_DIGEST;
        return S_OK;
    }

private:
    const CXml *Map;
    ALG_ID Algorithm;
    CDeploy *Deploy;
    HANDLE File;
    DWORD Used;
    size_t Next;
    CBytes Buffer;
};

class PlainFile : public ZipSink
{
public:
    PlainFile(LPCWSTR Path) { File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL); }
    ~PlainFile() { if (File != INVALID_HANDLE_VALUE) CloseHandle(File); }
    HRESULT Write(const BYTE *Data, DWORD Size)
    {
        DWORD Written;
        return WriteFile(File, Data, Size, &Written, NULL) && Written == Size ? S_OK : HRESULT_FROM_WIN32(GetLastError());
    }
    HANDLE File;
};

static CStringW TempName()
{
    WCHAR Folder[MAX_PATH], Name[MAX_PATH];
    if (!GetTempPathW(_countof(Folder), Folder) || !GetTempFileNameW(Folder, L"apx", 0, Name))
        return L"";
    return Name;
}

static BOOL MakeFolderFor(const CStringW &File)
{
    int Error = SHCreateDirectoryExW(NULL, File.Left(File.ReverseFind('\\')), NULL);
    return Error == ERROR_SUCCESS || Error == ERROR_ALREADY_EXISTS || Error == ERROR_FILE_EXISTS;
}

static BOOL IsFolder(LPCWSTR Path)
{
    DWORD Attributes = GetFileAttributesW(Path);
    return Attributes != INVALID_FILE_ATTRIBUTES && (Attributes & FILE_ATTRIBUTE_DIRECTORY);
}

/* Signature, block map and manifest of an open package: nothing is believed before this says yes */
static HRESULT CheckPackage(CZip &Zip, Manifest &m, Signature &s, CHolder<CXml> &Map, ALG_ID &Algorithm)
{
    CBytes P7x, MapBytes, Types, ManifestBytes;
    BYTE Hash[64];
    DWORD HashSize;
    HRESULT hr;
    BOOL Bundle = Zip.Find(L"AppxMetadata\\AppxBundleManifest.xml") >= 0;
    LPCWSTR ManifestName = Bundle ? L"AppxMetadata\\AppxBundleManifest.xml" : L"AppxManifest.xml";

    if (Zip.Find(ManifestName) < 0)
        return DEP_E_OPEN;
    if (FAILED(Zip.ReadAll(L"AppxSignature.p7x", P7x)))
        return TRUST_E_NOSIGNATURE_;
    if (FAILED(hr = Zip.ReadAll(L"AppxBlockMap.xml", MapBytes, 256 * 1024 * 1024)) ||
        FAILED(hr = Zip.ReadAll(L"[Content_Types].xml", Types)) || FAILED(hr = Zip.ReadAll(ManifestName, ManifestBytes)) ||
        FAILED(hr = VerifySignature(P7x, s)))
        return hr;

    Algorithm = s.HashSize == 32 ? CALG_SHA_256 : s.HashSize == 48 ? CALG_SHA_384 : CALG_SHA_512;
    HashSize = sizeof(Hash);
    if (FAILED(HashData(Algorithm, MapBytes.GetData(), (DWORD)MapBytes.GetCount(), Hash, &HashSize)) || memcmp(Hash, s.BlockMap, s.HashSize))
        return TRUST_E_DIGEST;
    HashSize = sizeof(Hash);
    if (FAILED(HashData(Algorithm, Types.GetData(), (DWORD)Types.GetCount(), Hash, &HashSize)) || memcmp(Hash, s.ContentTypes, s.HashSize))
        return TRUST_E_DIGEST;

    CXml *Root;
    if (FAILED(CXml::Parse(MapBytes, &Root)))
        return APPX_E_INVALID_BLOCKMAP_;
    Map.Attach(Root);
    CStringW Method = Root->Attr(L"HashMethod");
    Algorithm = Method.Find(L"#sha512") >= 0 ? CALG_SHA_512 : Method.Find(L"#sha384") >= 0 ? CALG_SHA_384 : CALG_SHA_256;

    /* The manifest itself, before it's read */
    for (size_t i = 0; i < Root->Children.GetCount(); i++)
    {
        if (CStringW(Root->Children[i]->Attr(L"Name")).CompareNoCase(ManifestName))
            continue;
        CheckedFile Check(Root->Children[i], Algorithm, NULL);
        if (FAILED(hr = Check.Write(ManifestBytes.GetData(), (DWORD)ManifestBytes.GetCount())) || FAILED(hr = Check.Finish()))
            return hr;
        if (FAILED(hr = ReadManifest(ManifestBytes, m)))
            return hr;
        return m.Bundle == Bundle && SamePublisher(m.Publisher, s.Publisher) ? S_OK : APPX_E_INVALID_MANIFEST_;
    }
    return TRUST_E_DIGEST;
}

static LPCWSTR Explain(HRESULT hr)
{
    switch (hr)
    {
        case TRUST_E_NOSIGNATURE_: return L"The package isn't signed.";
        case TRUST_E_DIGEST: return L"The package was changed after its maker signed it, or the download is damaged.";
        case CERT_E_EXPIRED_: return L"The maker's certificate has ended, and nothing shows that the package was signed before that.";
        case CERT_E_UNTRUSTEDROOT_: case CERT_E_CHAINING: return L"PawOS doesn't know who vouches for the maker of this package.";
        case APPX_E_INVALID_MANIFEST_: return L"The description inside the package is wrong, or its maker isn't the one who signed it.";
        case DEP_E_OPEN: return L"This file isn't an app package.";
        default: return L"The package can't be read.";
    }
}

HRESULT CDeploy::StageFile(LPCWSTR Path, const Manifest *Bundle, CStringW &FullName)
{
    CZip Zip;
    Manifest m;
    Signature s;
    CHolder<CXml> Map;
    ALG_ID Algorithm;
    HRESULT hr;

    if (FAILED(hr = Zip.Open(Path)) || FAILED(hr = CheckPackage(Zip, m, s, Map, Algorithm)))
        return Fail(hr, L"%s", Explain(hr));
    if (Bundle && (m.Bundle || m.Name != Bundle->Name || !SamePublisher(m.Publisher, Bundle->Publisher)))
        return Fail(DEP_E_INVALID, L"The bundle and the package in it don't belong together.");

    FullName = m.FullName();
    PackageRecord Record;
    Record.FullName = FullName;
    Record.Name = m.Name;
    Record.Publisher = m.Publisher;
    Record.Path = PackagesFolder() + L"\\" + FullName;
    Record.DisplayName = m.DisplayName;
    Record.PublisherName = m.PublisherName;
    Record.Description = m.Description;
    Record.Logo = m.Logo;
    Record.BundleName = Bundle ? Bundle->FullName() : L"";
    Record.Flags = (m.Framework ? PKG_FRAMEWORK : 0) | (m.Resource ? PKG_RESOURCE : 0) | (m.Optional ? PKG_OPTIONAL : 0) | (m.Bundle ? PKG_BUNDLE : 0);
    Record.SignatureKind = s.Store ? 3 : 1;
    Record.Registered = FALSE;
    GetSystemTimeAsFileTime((FILETIME *)&Record.InstallTime);

    if (m.Bundle)
    {
        if (m.Packages.IsEmpty())
            return Fail(DEP_E_PREREQUISITE, L"The bundle has no program for this kind of PC.");
        int Index = Zip.Find(m.Packages[0]);
        CStringW Inner = TempName();
        if (Index < 0 || Inner.IsEmpty())
            return Fail(APPX_E_MISSING_FILE, L"The bundle is incomplete.");
        {
            PlainFile File(Inner);
            hr = File.File == INVALID_HANDLE_VALUE ? HRESULT_FROM_WIN32(GetLastError()) : Zip.Extract(Index, File);
        }
        if (FAILED(hr))
            Fail(hr, L"The package can't be taken out of its bundle.");
        else
            hr = StageFile(Inner, &m, FullName);
        DeleteFileW(Inner);
        if (FAILED(hr))
            return hr;
        /* The bundle stays in the list too: programs look up its version */
        CStringW Copy = Record.Path + L"\\AppxMetadata\\AppxBundleManifest.xml";
        if (MakeFolderFor(Copy))
        {
            PlainFile File(Copy);
            if (File.File != INVALID_HANDLE_VALUE)
                Zip.Extract(Zip.Find(L"AppxMetadata\\AppxBundleManifest.xml"), File);
        }
        SavePackage(Record);
        return S_OK;
    }

    if (m.Arch != PROCESSOR_ARCHITECTURE_NEUTRAL && m.Arch != PROCESSOR_ARCHITECTURE_INTEL && m.Arch != PROCESSOR_ARCHITECTURE_AMD64)
        return Fail(DEP_E_PREREQUISITE, L"%s is made for another kind of processor (%s).", (LPCWSTR)m.Name, ArchText(m.Arch));
    if (m.MinOs > OS_VERSION)
        return Fail(DEP_E_PREREQUISITE, L"%s needs Windows %s or newer.", (LPCWSTR)m.Name, (LPCWSTR)VersionText(m.MinOs));
    BOOL Startable = m.Applications.IsEmpty();
    for (size_t i = 0; i < m.Applications.GetCount(); i++)
        if (m.Applications[i].FullTrust && !m.Applications[i].Executable.IsEmpty())
            Startable = TRUE;
    if (!Startable)
        return Fail(DEP_E_PREREQUISITE, L"%s only runs inside Windows' own app system, which PawOS doesn't have.", (LPCWSTR)m.Name);

    CArray<PackageRecord> List;
    ListPackages(List);
    for (size_t i = 0; i < List.GetCount() && !AnyVersion && !m.Framework; i++)
        if (List[i].Registered && !List[i].Name.CompareNoCase(m.Name) && List[i].Publisher == m.Publisher && List[i].Version > m.Version)
            return Fail(DEP_E_DOWNGRADE, L"A newer version (%s) is installed.", (LPCWSTR)VersionText(List[i].Version));

    PackageRecord Old;
    if (LoadPackage(FullName, Old) && IsFolder(Old.Path))
        return S_OK;    /* It's here already */

    /* Every file must be in the block map, and every byte must match it */
    size_t Hint = 0;        /* The block map lists the files in the order of the package, mostly */
    Total = 1;
    Done = 0;
    for (size_t i = 0; i < Zip.Entries.GetCount(); i++)
        Total += Zip.Entries[i].Size;

    CStringW Folder = Record.Path + L".new";
    DeleteTree(Folder);
    hr = S_OK;
    for (size_t i = 0; i < Zip.Entries.GetCount() && SUCCEEDED(hr); i++)
    {
        const CStringW &Name = Zip.Entries[i].Name;
        const CXml *Node = NULL;
        if (!Name.CompareNoCase(L"AppxSignature.p7x") || !Name.CompareNoCase(L"AppxBlockMap.xml") ||
            !Name.CompareNoCase(L"[Content_Types].xml") || !Name.CompareNoCase(L"AppxMetadata\\CodeIntegrity.cat"))
            continue;
        for (size_t k = 0, Count = Map->Children.GetCount(); k < Count && !Node; k++)
        {
            const CXml *One = Map->Children[(Hint + k) % Count];
            if (One->Name == L"File" && !_wcsicmp(One->Attr(L"Name"), Name))
            {
                Node = One;
                Hint = (Hint + k + 1) % Count;
            }
        }
        if (!Node)
        {
            ERR("%s isn't in the block map\n", debugstr_w(Name));
            hr = TRUST_E_DIGEST;
            break;
        }
        CStringW Target = Folder + L"\\" + Name;
        CheckedFile File(Node, Algorithm, this);
        if (!MakeFolderFor(Target))
            hr = HRESULT_FROM_WIN32(GetLastError());
        else if (SUCCEEDED(hr = File.Open(Target)) && SUCCEEDED(hr = Zip.Extract((int)i, File)))
            hr = File.Finish();
        if (FAILED(hr))
            ERR("%s: %08lx\n", debugstr_w(Target), hr);
    }
    if (SUCCEEDED(hr))
    {
        if (IsFolder(Record.Path))
            DeleteTree(Record.Path);
        if (!MoveFileExW(Folder, Record.Path, 0))
            hr = HRESULT_FROM_WIN32(GetLastError());
    }
    if (SUCCEEDED(hr))
        hr = SavePackage(Record);
    if (FAILED(hr))
    {
        DeleteTree(Folder);
        if (hr == TRUST_E_DIGEST || hr == APPX_E_CORRUPT)
            return Fail(hr, L"%s", Explain(TRUST_E_DIGEST));
        return Fail(hr, L"%s can't be copied onto this PC.", (LPCWSTR)m.Name);
    }
    return S_OK;
}

static BOOL FindDependency(const Dependency &d, UINT32 Arch, PackageRecord &Out)
{
    CArray<PackageRecord> List;
    BOOL Found = FALSE;
    ListPackages(List);
    for (size_t i = 0; i < List.GetCount(); i++)
    {
        if (List[i].Name.CompareNoCase(d.Name) || List[i].Version < d.MinVersion || !SamePublisher(List[i].Publisher, d.Publisher) ||
            (List[i].Arch != Arch && List[i].Arch != PROCESSOR_ARCHITECTURE_NEUTRAL && Arch != PROCESSOR_ARCHITECTURE_NEUTRAL))
            continue;
        if (!Found || List[i].Version > Out.Version)
            Out = List[i];
        Found = TRUE;
    }
    return Found;
}

static BOOL LoadManifest(const PackageRecord &Record, Manifest &m)
{
    CBytes Data;
    HANDLE File = CreateFileW(Record.Path + L"\\AppxManifest.xml", GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    DWORD Size, Got = 0;

    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    Size = GetFileSize(File, NULL);
    BOOL Ok = Size < 64 * 1024 * 1024 && Data.SetCount(Size) && ReadFile(File, Data.GetData(), Size, &Got, NULL) && Got == Size;
    CloseHandle(File);
    return Ok && SUCCEEDED(ReadManifest(Data, m));
}

/* "file:///C:/a%20b.msix", "https://..." or a plain path. Temporary: the caller deletes it. */
static HRESULT LocalFile(LPCWSTR Source, CStringW &Path, BOOL &Temporary)
{
    Temporary = FALSE;
    if (!_wcsnicmp(Source, L"http://", 7) || !_wcsnicmp(Source, L"https://", 8))
    {
        Path = TempName();
        if (Path.IsEmpty())
            return E_FAIL;
        Temporary = TRUE;
        HRESULT hr = URLDownloadToFileW(NULL, Source, Path, 0, NULL);
        if (FAILED(hr))
            DeleteFileW(Path);
        return hr;
    }
    if (!_wcsnicmp(Source, L"file:", 5))
    {
        WCHAR Text[2048];
        DWORD Length = _countof(Text);
        HRESULT hr = PathCreateFromUrlW(Source, Text, &Length, 0);
        if (FAILED(hr))
            return hr;
        Path = Text;
        return S_OK;
    }
    Path = Source;
    return S_OK;
}

HRESULT CDeploy::StageDependencies(const Manifest &m, const CStringList &Dependencies)
{
    for (size_t i = 0; i < Dependencies.GetCount(); i++)
    {
        CStringW Path, Name;
        BOOL Temporary;
        HRESULT hr = LocalFile(Dependencies[i], Path, Temporary);
        if (FAILED(hr))
            return Fail(hr, L"Can't get %s.", (LPCWSTR)Dependencies[i]);
        hr = StageFile(Path, NULL, Name);
        if (Temporary)
            DeleteFileW(Path);
        if (FAILED(hr) && hr != DEP_E_DOWNGRADE)
            return hr;
    }
    for (size_t i = 0; i < m.Dependencies.GetCount(); i++)
    {
        PackageRecord Found;
        if (!FindDependency(m.Dependencies[i], m.Arch, Found))
            return Fail(DEP_E_DEPENDENCY, L"%s needs the package %s, version %s or newer.", (LPCWSTR)m.Name,
                        (LPCWSTR)m.Dependencies[i].Name, (LPCWSTR)VersionText(m.Dependencies[i].MinVersion));
    }
    return S_OK;
}

HRESULT CDeploy::Stage(LPCWSTR Source, const CStringList &Dependencies, CStringW &FullName)
{
    CStringW Path;
    BOOL Temporary;
    PackageRecord Record;
    Manifest m;
    HRESULT hr = LocalFile(Source, Path, Temporary);

    if (FAILED(hr))
        return Fail(hr, L"Can't get %s.", Source);
    hr = StageFile(Path, NULL, FullName);
    if (Temporary)
        DeleteFileW(Path);
    if (FAILED(hr))
        return hr;
    if (!LoadPackage(FullName, Record) || !LoadManifest(Record, m))
        return Fail(DEP_E_NOT_FOUND, L"%s is gone again.", (LPCWSTR)FullName);
    hr = StageDependencies(m, Dependencies);
    if (FAILED(hr) && !Record.Registered)
    {
        DeleteTree(Record.Path);
        ForgetPackage(Record.FullName);
        ForgetPackage(Record.BundleName);
    }
    return hr;
}

/* ---- the Start menu, the list of programs, links ---- */

/* Names can be a pointer into the package's table of texts. Then the package's own name is the best there is. */
static CStringW PlainText(const CStringW &Text, const CStringW &PackageName)
{
    if (!Text.IsEmpty() && _wcsnicmp(Text, L"ms-resource:", 12))
        return Text;
    return PackageName.Mid(PackageName.ReverseFind('.') + 1);
}

static CStringW FileNameOf(CStringW Text)
{
    CStringW Name;
    for (int i = 0; i < Text.GetLength(); i++)
        Name += Text[i] < 32 || wcschr(L"\\/:*?\"<>|", Text[i]) ? L' ' : Text[i];
    Name.Trim(L" .");
    return Name.Left(100);
}

static CStringW SystemFile(LPCWSTR Name)
{
    WCHAR Path[MAX_PATH];
    GetWindowsDirectoryW(Path, _countof(Path));
    return CStringW(Path) + L"\\system32\\" + Name;
}

/* What starts an app. With other packages it builds on, our own starter shows Windows where those are. */
static void StartCommand(const PackageRecord &Record, const Manifest &m, const Application &App, CStringW &File, CStringW &Arguments)
{
    if (m.Dependencies.IsEmpty())
    {
        File = Record.Path + L"\\" + App.Executable;
        Arguments = App.Parameters;
    }
    else
    {
        File = SystemFile(L"rundll32.exe");
        Arguments = L"appxdeploymentclient.dll,StartPackage " + Record.FamilyName() + L"!" + App.Id;
    }
}

class Undo
{
public:
    Undo(LPCWSTR FullName) : FullName(FullName) {}
    ~Undo()
    {
        CRegKey List, Key;
        CStringW Text;
        for (size_t i = 0; i < Lines.GetCount(); i++)
        {
            Text += Lines[i];
            Text += L'\n';
        }
        CBytes Multi;
        Multi.SetCount((Text.GetLength() + 1) * sizeof(WCHAR));
        LPWSTR p = (LPWSTR)Multi.GetData();
        memcpy(p, (LPCWSTR)Text, Multi.GetCount());
        for (; *p; p++)
            if (*p == '\n')
                *p = 0;
        List.Attach(OpenPackages(KEY_ALL_ACCESS));
        if (List && Key.Open(List, FullName, KEY_ALL_ACCESS | KEY_WOW64_64KEY) == ERROR_SUCCESS)
            RegSetValueExW(Key, L"Undo", 0, REG_MULTI_SZ, Multi.GetData(), (DWORD)Multi.GetCount());
    }
    CStringW FullName;
    CStringList Lines;
};

static BOOL KeyExists(LPCWSTR Path)
{
    CRegKey Key;
    return Key.Open(HKEY_LOCAL_MACHINE, Path, KEY_READ | KEY_WOW64_64KEY) == ERROR_SUCCESS;
}

static BOOL MakeKey(CRegKey &Key, Undo &Back, const CStringW &Path)
{
    if (Key.Create(HKEY_LOCAL_MACHINE, Path, NULL, 0, KEY_ALL_ACCESS | KEY_WOW64_64KEY) != ERROR_SUCCESS)
        return FALSE;
    Back.Lines.Add(L"K" + Path);
    return TRUE;
}

static void MakeShortcut(Undo &Back, const CStringW &Name, LPCWSTR File, LPCWSTR Arguments, LPCWSTR Icon, LPCWSTR Folder)
{
    WCHAR Menu[MAX_PATH];
    CComPtr<IShellLinkW> Link;
    CComPtr<IPersistFile> Saver;

    if (Name.IsEmpty() || FAILED(SHGetFolderPathW(NULL, CSIDL_COMMON_PROGRAMS | CSIDL_FLAG_CREATE, NULL, 0, Menu)) ||
        FAILED(CoCreateInstance(CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (void **)&Link)))
        return;
    Link->SetPath(File);
    Link->SetArguments(Arguments);
    Link->SetIconLocation(Icon, 0);
    Link->SetWorkingDirectory(Folder);
    CStringW Path = CStringW(Menu) + L"\\" + Name + L".lnk";
    if (SUCCEEDED(Link->QueryInterface(IID_IPersistFile, (void **)&Saver)) && SUCCEEDED(Saver->Save(Path, TRUE)))
    {
        Back.Lines.Add(L"F" + Path);
        SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW, Path, NULL);
    }
}

static DWORD FolderKilobytes(const CStringW &Path)
{
    WIN32_FIND_DATAW Found;
    HANDLE Find = FindFirstFileW(Path + L"\\*", &Found);
    UINT64 Size = 0;
    if (Find == INVALID_HANDLE_VALUE)
        return 0;
    do
    {
        if (!wcscmp(Found.cFileName, L".") || !wcscmp(Found.cFileName, L".."))
            continue;
        if (Found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            Size += (UINT64)FolderKilobytes(Path + L"\\" + Found.cFileName) * 1024;
        else
            Size += ((UINT64)Found.nFileSizeHigh << 32) | Found.nFileSizeLow;
    } while (FindNextFileW(Find, &Found));
    FindClose(Find);
    return (DWORD)(Size / 1024);
}

HRESULT CDeploy::Register(LPCWSTR FullName)
{
    PackageRecord Record;
    Manifest m;

    if (!LoadPackage(FullName, Record))
        return Fail(DEP_E_NOT_FOUND, L"%s isn't on this PC.", FullName);
    if (Record.Flags & PKG_BUNDLE)
    {
        CArray<PackageRecord> List;
        ListPackages(List);
        for (size_t i = 0; i < List.GetCount(); i++)
            if (!List[i].BundleName.CompareNoCase(FullName))
                return Register(List[i].FullName);
        return Fail(DEP_E_NOT_FOUND, L"The package out of %s isn't on this PC.", FullName);
    }
    if (!LoadManifest(Record, m))
        return Fail(DEP_E_NOT_FOUND, L"%s has lost its files.", FullName);
    for (size_t i = 0; i < m.Dependencies.GetCount(); i++)
    {
        PackageRecord Found;
        if (!FindDependency(m.Dependencies[i], m.Arch, Found))
            return Fail(DEP_E_DEPENDENCY, L"%s needs the package %s.", (LPCWSTR)m.Name, (LPCWSTR)m.Dependencies[i].Name);
        if (!Found.Registered && FAILED(Register(Found.FullName)))
            return Result.hr;
    }
    if (Record.Registered)
        return S_OK;

    /* An older version makes room */
    CArray<PackageRecord> List, Older;
    ListPackages(List);
    for (size_t i = 0; i < List.GetCount() && !(Record.Flags & PKG_FRAMEWORK); i++)
        if (!List[i].FamilyName().CompareNoCase(Record.FamilyName()) && List[i].FullName.CompareNoCase(FullName) &&
            List[i].FullName.CompareNoCase(Record.BundleName) && List[i].Arch == Record.Arch)
        {
            Unregister(List[i]);
            Older.Add(List[i]);
        }

    Undo Back(FullName);
    CStringW Title = PlainText(Record.DisplayName, Record.Name), Icon;
    for (size_t i = 0; i < m.Applications.GetCount(); i++)
    {
        const Application &App = m.Applications[i];
        CStringW File, Arguments, Exe = Record.Path + L"\\" + App.Executable;
        if (!App.FullTrust || App.Executable.IsEmpty())
            continue;
        if (Icon.IsEmpty() || App.Listed)
            Icon = Exe;
        StartCommand(Record, m, App, File, Arguments);
        if (App.Listed)
            MakeShortcut(Back, FileNameOf(PlainText(App.DisplayName, Title)), File, Arguments, Exe, Record.Path);

        for (size_t j = 0; j < App.Aliases.GetCount(); j++)
        {
            CRegKey Key;
            CStringW Path = APP_PATHS_KEY + App.Aliases[j];
            if (!KeyExists(Path) && MakeKey(Key, Back, Path))
                Key.SetStringValue(NULL, Exe);
        }
        for (size_t j = 0; j < App.Protocols.GetCount(); j++)
        {
            CRegKey Key, Command;
            CStringW Path = L"SOFTWARE\\Classes\\" + App.Protocols[j].Name;
            if (KeyExists(Path) || !MakeKey(Key, Back, Path))
                continue;
            Key.SetStringValue(NULL, L"URL:" + App.Protocols[j].Name);
            Key.SetStringValue(L"URL Protocol", L"");
            CStringW Line = App.Protocols[j].Parameters.IsEmpty() ? CStringW(L"\"%1\"") : App.Protocols[j].Parameters;
            if (Command.Create(Key, L"shell\\open\\command", NULL, 0, KEY_ALL_ACCESS | KEY_WOW64_64KEY) == ERROR_SUCCESS)
                Command.SetStringValue(NULL, L"\"" + File + L"\" " + (Arguments.IsEmpty() ? L"" : Arguments + L" ") + Line);
        }
    }

    if (!m.Applications.IsEmpty())
    {
        CRegKey Key;
        if (MakeKey(Key, Back, UNINSTALL_KEY + Record.FamilyName()))
        {
            Key.SetStringValue(L"DisplayName", Title);
            Key.SetStringValue(L"DisplayVersion", VersionText(Record.Version));
            Key.SetStringValue(L"Publisher", PlainText(Record.PublisherName, Record.Name));
            Key.SetStringValue(L"DisplayIcon", Icon);
            Key.SetStringValue(L"InstallLocation", Record.Path);
            Key.SetStringValue(L"UninstallString", SystemFile(L"rundll32.exe") + L" appxdeploymentclient.dll,RemovePackage " + FullName);
            Key.SetStringValue(L"QuietUninstallString", SystemFile(L"rundll32.exe") + L" appxdeploymentclient.dll,RemovePackage /quiet " + FullName);
            Key.SetDWORDValue(L"EstimatedSize", FolderKilobytes(Record.Path));
            Key.SetDWORDValue(L"NoModify", 1);
            Key.SetDWORDValue(L"NoRepair", 1);
        }
    }
    Record.Registered = TRUE;
    HRESULT hr = SavePackage(Record);
    if (FAILED(hr))
        return Fail(hr, L"%s can't be added to the list of packages.", FullName);

    PackageRecord Bundle;
    if (LoadPackage(Record.BundleName, Bundle) && !Bundle.Registered)
    {
        Bundle.Registered = TRUE;
        SavePackage(Bundle);
    }
    for (size_t i = 0; i < Older.GetCount(); i++)
    {
        DeleteTree(Older[i].Path);
        ForgetPackage(Older[i].FullName);
    }
    Result.Registered = TRUE;
    return S_OK;
}

HRESULT CDeploy::RegisterFamily(LPCWSTR Family)
{
    CArray<PackageRecord> List;
    int Best = -1;
    ListPackages(List);
    for (size_t i = 0; i < List.GetCount(); i++)
        if (!List[i].FamilyName().CompareNoCase(Family) && !(List[i].Flags & PKG_BUNDLE) &&
            (Best < 0 || List[i].Version > List[Best].Version))
            Best = (int)i;
    return Best < 0 ? Fail(DEP_E_NOT_FOUND, L"%s isn't on this PC.", Family) : Register(List[Best].FullName);
}

HRESULT CDeploy::Unregister(PackageRecord &Record)
{
    CRegKey List, Key;
    WCHAR Lines[8192];
    ULONG Length = _countof(Lines);

    List.Attach(OpenPackages(KEY_ALL_ACCESS));
    if (!List || Key.Open(List, Record.FullName, KEY_ALL_ACCESS | KEY_WOW64_64KEY) != ERROR_SUCCESS)
        return E_ACCESSDENIED;
    if (Key.QueryMultiStringValue(L"Undo", Lines, &Length) == ERROR_SUCCESS)
    {
        for (LPCWSTR p = Lines; *p; p += wcslen(p) + 1)
        {
            if (*p == 'F')
            {
                DeleteFileW(p + 1);
                SHChangeNotify(SHCNE_DELETE, SHCNF_PATHW, p + 1, NULL);
            }
            else if (*p == 'K')
            {
                CStringW Path = p + 1;
                CRegKey Parent;
                if (Parent.Open(HKEY_LOCAL_MACHINE, Path.Left(Path.ReverseFind('\\')), KEY_ALL_ACCESS | KEY_WOW64_64KEY) == ERROR_SUCCESS)
                    Parent.RecurseDeleteKey(Path.Mid(Path.ReverseFind('\\') + 1));
            }
        }
        Key.DeleteValue(L"Undo");
    }
    Record.Registered = FALSE;
    return SavePackage(Record);
}

HRESULT CDeploy::Remove(LPCWSTR FullName)
{
    PackageRecord Record;
    CArray<PackageRecord> List;
    HRESULT hr;

    if (!LoadPackage(FullName, Record))
        return Fail(DEP_E_NOT_FOUND, L"%s isn't on this PC.", FullName);
    ListPackages(List);
    for (size_t i = 0; i < List.GetCount(); i++)
    {
        BOOL Together = !List[i].FullName.CompareNoCase(FullName) || !List[i].BundleName.CompareNoCase(FullName) ||
                        !List[i].FullName.CompareNoCase(Record.BundleName);
        if (!Together)
            continue;
        if (FAILED(hr = Unregister(List[i])))
            return Fail(hr, L"%s can't be removed. That needs an administrator.", FullName);
        /* Only what we put there ourselves */
        if (!_wcsnicmp(List[i].Path, PackagesFolder() + L"\\", PackagesFolder().GetLength() + 1))
            DeleteTree(List[i].Path);
        ForgetPackage(List[i].FullName);
    }
    return S_OK;
}

void RunJob(const Job &What, JobResult &Result, JobProgress Progress, void *Context)
{
    /* One at a time, like Windows' service does it */
    HANDLE Lock = CreateMutexW(NULL, FALSE, L"Global\\PawOSAppPackages");
    if (Lock)
        WaitForSingleObject(Lock, INFINITE);

    CDeploy Deploy(Result, Progress, Context, What.AnyVersion);
    CStringW FullName;
    HRESULT hr = S_OK;
    TRACE("job %d, %s\n", What.Kind, debugstr_w(What.Source));
    switch (What.Kind)
    {
        case JOB_ADD:
            if (SUCCEEDED(hr = Deploy.Stage(What.Source, What.Dependencies, FullName)))
                hr = Deploy.Register(FullName);
            break;
        case JOB_STAGE:
            hr = Deploy.Stage(What.Source, What.Dependencies, FullName);
            break;
        case JOB_REGISTER:
            hr = Deploy.Register(What.Source);
            break;
        case JOB_REGISTER_FAMILY:
            hr = Deploy.RegisterFamily(What.Source);
            break;
        case JOB_REMOVE:
            hr = Deploy.Remove(What.Source);
            break;
        case JOB_PROVISION:
            if (FAILED(hr = SetProvisioned(What.Source, TRUE)))
                Deploy.Fail(hr, L"%s isn't on this PC.", (LPCWSTR)What.Source);
            else
                hr = Deploy.RegisterFamily(What.Source);
            break;
        case JOB_DEPROVISION:
            hr = SetProvisioned(What.Source, FALSE);
            break;
        case JOB_NOTHING:
            break;
    }
    Result.hr = hr;
    if (SUCCEEDED(hr) && Progress)
        Progress(Context, 100);
    TRACE("job done: %08lx\n", hr);
    if (Lock)
    {
        ReleaseMutex(Lock);
        CloseHandle(Lock);
    }
}

/* "Family_publisher!App": starts it, with the folders of the packages it builds on in the search path */
HRESULT StartPackagedApp(LPCWSTR AppId, int Show)
{
    CStringW Family = AppId, Id;
    CArray<PackageRecord> List;
    int Mark = Family.Find('!');

    if (Mark >= 0)
    {
        Id = Family.Mid(Mark + 1);
        Family = Family.Left(Mark);
    }
    ListPackages(List);
    for (size_t i = 0; i < List.GetCount(); i++)
    {
        Manifest m;
        if (!List[i].Registered || (List[i].Flags & PKG_BUNDLE) || List[i].FamilyName().CompareNoCase(Family) || !LoadManifest(List[i], m))
            continue;
        for (size_t j = 0; j < m.Applications.GetCount(); j++)
        {
            const Application &App = m.Applications[j];
            if ((!Id.IsEmpty() && App.Id.CompareNoCase(Id)) || !App.FullTrust || App.Executable.IsEmpty())
                continue;
            CStringW Path;
            for (size_t k = 0; k < m.Dependencies.GetCount(); k++)
            {
                PackageRecord Found;
                if (FindDependency(m.Dependencies[k], m.Arch, Found))
                    Path += Found.Path + L";";
            }
            DWORD Length = GetEnvironmentVariableW(L"PATH", NULL, 0);
            CStringW Old;
            if (Length)
            {
                GetEnvironmentVariableW(L"PATH", Old.GetBuffer(Length), Length);
                Old.ReleaseBuffer();
            }
            SetEnvironmentVariableW(L"PATH", Path + Old);

            CStringW Exe = List[i].Path + L"\\" + App.Executable;
            SHELLEXECUTEINFOW Info = { sizeof(Info) };
            Info.fMask = SEE_MASK_NOASYNC;
            Info.lpFile = Exe;
            Info.lpParameters = App.Parameters;
            Info.lpDirectory = List[i].Path;
            Info.nShow = Show;
            return ShellExecuteExW(&Info) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
        }
    }
    return DEP_E_NOT_FOUND;
}
