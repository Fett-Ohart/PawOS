/*
 * PROJECT:     PawOS app packages
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     What a package says about itself (AppxManifest.xml, AppxBundleManifest.xml)
 */
#include "appx.h"

WINE_DEFAULT_DEBUG_CHANNEL(appx);

UINT64 ParseVersion(LPCWSTR Text)
{
    UINT64 Version = 0;
    for (int i = 0; i < 4; i++)
    {
        LPWSTR End = NULL;
        unsigned long Part = Text && *Text ? wcstoul(Text, &End, 10) : 0;
        Version = (Version << 16) | (Part & 0xffff);
        Text = End && *End == '.' ? End + 1 : NULL;
    }
    return Version;
}

CStringW VersionText(UINT64 Version)
{
    CStringW Text;
    Text.Format(L"%u.%u.%u.%u", (UINT)(Version >> 48) & 0xffff, (UINT)(Version >> 32) & 0xffff,
                (UINT)(Version >> 16) & 0xffff, (UINT)Version & 0xffff);
    return Text;
}

static const struct { UINT32 Arch; LPCWSTR Text; } Archs[] =
{
    { PROCESSOR_ARCHITECTURE_INTEL, L"x86" }, { PROCESSOR_ARCHITECTURE_AMD64, L"x64" },
    { PROCESSOR_ARCHITECTURE_ARM, L"arm" }, { PROCESSOR_ARCHITECTURE_ARM64, L"arm64" },
    { PROCESSOR_ARCHITECTURE_NEUTRAL, L"neutral" },
};

LPCWSTR ArchText(UINT32 Arch)
{
    for (UINT i = 0; i < _countof(Archs); i++)
        if (Archs[i].Arch == Arch)
            return Archs[i].Text;
    return L"neutral";
}

static UINT32 ParseArch(LPCWSTR Text)
{
    for (UINT i = 0; i < _countof(Archs); i++)
        if (!_wcsicmp(Archs[i].Text, Text))
            return Archs[i].Arch;
    return PROCESSOR_ARCHITECTURE_NEUTRAL;
}

static void FillId(const Manifest &m, PACKAGE_ID &Id)
{
    ZeroMemory(&Id, sizeof(Id));
    Id.processorArchitecture = m.Arch;
    Id.version.Version = m.Version;
    Id.name = (PWSTR)(LPCWSTR)m.Name;
    Id.publisher = (PWSTR)(LPCWSTR)m.Publisher;
    Id.resourceId = (PWSTR)(LPCWSTR)m.ResourceId;
}

CStringW Manifest::FamilyName() const
{
    PACKAGE_ID Id;
    WCHAR Text[256];
    UINT32 Length = _countof(Text);
    FillId(*this, Id);
    return PackageFamilyNameFromId(&Id, &Length, Text) ? L"" : Text;
}

CStringW Manifest::PublisherId() const
{
    CStringW Family = FamilyName();
    return Family.Mid(Family.ReverseFind('_') + 1);
}

CStringW Manifest::FullName() const
{
    return Name + L"_" + VersionText(Version) + L"_" + ArchText(Arch) + L"_" + ResourceId + L"_" + PublisherId();
}

/* Names become folders and registry keys, so only what Windows allows too */
static BOOL PlainName(const CStringW &Text, int Least, int Most)
{
    if (Text.GetLength() < Least || Text.GetLength() > Most)
        return FALSE;
    for (int i = 0; i < Text.GetLength(); i++)
    {
        WCHAR c = Text[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.'))
            return FALSE;
    }
    return TRUE;
}

/* A path inside the package: no way out of its folder */
static BOOL InsidePath(const CStringW &Path)
{
    return !Path.IsEmpty() && Path[0] != '\\' && Path.Find(L"..") < 0 && Path.FindOneOf(L":*?\"<>|%") < 0;
}

static void ReadApplication(const CXml *Node, Application &App)
{
    App.Id = Node->Attr(L"Id");
    App.Executable = Node->Attr(L"Executable");
    App.Executable.Replace('/', '\\');
    App.Parameters = Node->Attr(L"Parameters");
    App.Listed = TRUE;
    CStringW Entry = Node->Attr(L"EntryPoint"), Behavior = Node->Attr(L"RuntimeBehavior");
    App.FullTrust = !Entry.CompareNoCase(L"Windows.FullTrustApplication") ||
                    !Entry.CompareNoCase(L"Windows.PartialTrustApplication") ||
                    !Behavior.CompareNoCase(L"packagedClassicApp") || !Behavior.CompareNoCase(L"win32App");

    if (const CXml *Visual = Node->Child(L"VisualElements"))
    {
        App.DisplayName = Visual->Attr(L"DisplayName");
        App.Listed = _wcsicmp(Visual->Attr(L"AppListEntry"), L"none") != 0;
    }
    const CXml *Extensions = Node->Child(L"Extensions");
    for (size_t i = 0; Extensions && i < Extensions->Children.GetCount(); i++)
    {
        const CXml *Extension = Extensions->Children[i];
        CStringW Category = Extension->Attr(L"Category");
        if (Category == L"windows.appExecutionAlias")
        {
            const CXml *List = Extension->Child(L"AppExecutionAlias");
            for (size_t j = 0; List && j < List->Children.GetCount(); j++)
            {
                CStringW Alias = List->Children[j]->Attr(L"Alias");
                if (InsidePath(Alias) && Alias.Find('\\') < 0)
                    App.Aliases.Add(Alias);
            }
        }
        else if (Category == L"windows.protocol")
        {
            if (const CXml *Protocol = Extension->Child(L"Protocol"))
            {
                AppProtocol One;
                One.Name = Protocol->Attr(L"Name");
                One.Parameters = Protocol->Attr(L"Parameters");
                CStringW Plain = One.Name;
                Plain.Replace(L"+", L"");
                if (PlainName(Plain, 2, 64))
                    App.Protocols.Add(One);
            }
        }
    }
}

HRESULT ReadManifest(const CBytes &Data, Manifest &Out)
{
    CXml *Parsed;
    HRESULT hr = CXml::Parse(Data, &Parsed);
    if (FAILED(hr))
        return APPX_E_INVALID_MANIFEST_;
    CHolder<CXml> Root(Parsed);

    const CXml *Identity = Root->Child(L"Identity");
    Out.Bundle = Root->Name == L"Bundle";
    if (!Identity || (!Out.Bundle && Root->Name != L"Package"))
        return APPX_E_INVALID_MANIFEST_;
    Out.Name = Identity->Attr(L"Name");
    Out.Publisher = Identity->Attr(L"Publisher");
    Out.Version = ParseVersion(Identity->Attr(L"Version"));
    Out.ResourceId = Identity->Attr(L"ResourceId");
    Out.Arch = Out.Bundle ? PROCESSOR_ARCHITECTURE_NEUTRAL : ParseArch(Identity->Attr(L"ProcessorArchitecture"));
    if (Out.Bundle)
        Out.ResourceId = L"~";
    if (!PlainName(Out.Name, 3, 50) || Out.Publisher.IsEmpty() ||
        (!Out.Bundle && !Out.ResourceId.IsEmpty() && !PlainName(Out.ResourceId, 1, 30)) || Out.PublisherId().GetLength() != 13)
        return APPX_E_INVALID_MANIFEST_;

    if (Out.Bundle)
    {
        const CXml *Packages = Root->Child(L"Packages");
        for (int Pass = 0; Pass < 3 && Packages; Pass++)
        {
            static const UINT32 Order[] = { PROCESSOR_ARCHITECTURE_AMD64, PROCESSOR_ARCHITECTURE_NEUTRAL, PROCESSOR_ARCHITECTURE_INTEL };
            for (size_t i = 0; i < Packages->Children.GetCount(); i++)
            {
                const CXml *One = Packages->Children[i];
                CStringW File = One->Attr(L"FileName");
                if (!_wcsicmp(One->Attr(L"Type"), L"application") && InsidePath(File) &&
                    ParseArch(One->Attr(L"Architecture")) == Order[Pass])
                    Out.Packages.Add(File);
            }
        }
        return S_OK;
    }

    if (const CXml *Properties = Root->Child(L"Properties"))
    {
        Out.DisplayName = Properties->ChildText(L"DisplayName");
        Out.PublisherName = Properties->ChildText(L"PublisherDisplayName");
        Out.Description = Properties->ChildText(L"Description");
        Out.Logo = Properties->ChildText(L"Logo");
        Out.Framework = !Properties->ChildText(L"Framework").CompareNoCase(L"true");
        Out.Resource = !Properties->ChildText(L"ResourcePackage").CompareNoCase(L"true");
    }
    if (const CXml *Dependencies = Root->Child(L"Dependencies"))
    {
        for (size_t i = 0; i < Dependencies->Children.GetCount(); i++)
        {
            const CXml *One = Dependencies->Children[i];
            if (One->Name == L"PackageDependency")
            {
                Dependency d;
                d.Name = One->Attr(L"Name");
                d.Publisher = One->Attr(L"Publisher");
                d.MinVersion = ParseVersion(One->Attr(L"MinVersion"));
                Out.Dependencies.Add(d);
            }
            else if (One->Name == L"MainPackageDependency")
                Out.Optional = TRUE;
            else if (One->Name == L"TargetDeviceFamily" &&
                     (!_wcsicmp(One->Attr(L"Name"), L"Windows.Desktop") || !_wcsicmp(One->Attr(L"Name"), L"Windows.Universal")))
            {
                UINT64 Least = ParseVersion(One->Attr(L"MinVersion"));
                if (!Out.MinOs || Least < Out.MinOs)
                    Out.MinOs = Least;
            }
        }
    }
    if (const CXml *Applications = Root->Child(L"Applications"))
    {
        for (size_t i = 0; i < Applications->Children.GetCount(); i++)
        {
            Application App;
            if (Applications->Children[i]->Name != L"Application")
                continue;
            ReadApplication(Applications->Children[i], App);
            if (!App.Executable.IsEmpty() && !InsidePath(App.Executable))
                return APPX_E_INVALID_MANIFEST_;
            Out.Applications.Add(App);
        }
    }
    return S_OK;
}
