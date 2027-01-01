/*
 * PROJECT:     PawOS app packages
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Shared declarations
 */
#pragma once

#include <stdarg.h>
#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winnls.h>
#include <wincrypt.h>
#include <objbase.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <urlmon.h>
#include <appmodel.h>
/* kernel32 has it; the header only shows it to some programs */
EXTERN_C LONG WINAPI PackageFamilyNameFromId(const PACKAGE_ID *, UINT32 *, PWSTR);
#include <atlbase.h>
#include <atlstr.h>
#include <inspectable.h>
#include <activation.h>
#include <wine/debug.h>

/* A list that grows. Ours because ATL's here has neither InsertAt nor RemoveAt. */
template <class T>
class CArray
{
public:
    CArray() : Items(NULL), Count(0), Room(0) {}
    CArray(const CArray &Other) : Items(NULL), Count(0), Room(0) { *this = Other; }
    ~CArray() { delete[] Items; }
    CArray &operator=(const CArray &Other)
    {
        if (this != &Other)
        {
            SetCount(0);
            for (size_t i = 0; i < Other.Count; i++)
                Add(Other.Items[i]);
        }
        return *this;
    }
    size_t GetCount() const { return Count; }
    BOOL IsEmpty() const { return !Count; }
    T *GetData() { return Items; }
    const T *GetData() const { return Items; }
    T &operator[](size_t Index) { return Items[Index]; }
    const T &operator[](size_t Index) const { return Items[Index]; }
    BOOL SetCount(size_t New)
    {
        if (New > Room)
        {
            size_t Bigger = max(New, Room * 2);
            T *Fresh = new T[Bigger];
            if (!Fresh)
                return FALSE;
            for (size_t i = 0; i < Count; i++)
                Fresh[i] = Items[i];
            delete[] Items;
            Items = Fresh;
            Room = Bigger;
        }
        Count = New;
        return TRUE;
    }
    void Add(const T &Item)
    {
        if (SetCount(Count + 1))
            Items[Count - 1] = Item;
    }
    void InsertAt(size_t Index, const T &Item)
    {
        if (!SetCount(Count + 1))
            return;
        for (size_t i = Count - 1; i > Index; i--)
            Items[i] = Items[i - 1];
        Items[Index] = Item;
    }
    void RemoveAt(size_t Index)
    {
        for (size_t i = Index + 1; i < Count; i++)
            Items[i - 1] = Items[i];
        Count--;
    }
    void RemoveAll()
    {
        delete[] Items;
        Items = NULL;
        Count = Room = 0;
    }

private:
    T *Items;
    size_t Count, Room;
};

/* Deletes what it holds */
template <class T>
class CHolder
{
public:
    CHolder(T *Item = NULL) : Item(Item) {}
    ~CHolder() { delete Item; }
    void Attach(T *New) { delete Item; Item = New; }
    T *operator->() const { return Item; }

private:
    CHolder(const CHolder &);
    CHolder &operator=(const CHolder &);
    T *Item;
};

/* What Windows answers for packages */
#define APPX_E_PACKAGING_INTERNAL_   ((HRESULT)0x80080200L)
#define APPX_E_MISSING_FILE          ((HRESULT)0x80080203L)
#define APPX_E_INVALID_MANIFEST_     ((HRESULT)0x80080204L)
#define APPX_E_INVALID_BLOCKMAP_     ((HRESULT)0x80080205L)
#define APPX_E_CORRUPT               ((HRESULT)0x80080206L)
#define DEP_E_OPEN                   ((HRESULT)0x80073CF0L)
#define DEP_E_NOT_FOUND              ((HRESULT)0x80073CF1L)
#define DEP_E_INVALID                ((HRESULT)0x80073CF2L)
#define DEP_E_DEPENDENCY             ((HRESULT)0x80073CF3L)
#define DEP_E_REMOVE                 ((HRESULT)0x80073CFAL)
#define DEP_E_PREREQUISITE           ((HRESULT)0x80073CFDL)
#define DEP_E_DOWNGRADE              ((HRESULT)0x80073D06L)
#define TRUST_E_NOSIGNATURE_         ((HRESULT)0x800B0100L)
#define TRUST_E_DIGEST               ((HRESULT)0x80096010L)
#define CERT_E_EXPIRED_              ((HRESULT)0x800B0101L)
#define CERT_E_UNTRUSTEDROOT_        ((HRESULT)0x800B0109L)

typedef CArray<CStringW> CStringList;
typedef CArray<BYTE> CBytes;

/* ---- zip.cpp: reading the package file ---- */
struct ZipEntry
{
    CStringW Name;          /* With backslashes, the way the block map writes it */
    UINT64 Packed, Size, Offset;
    DWORD Crc;
    WORD Method;
};

class ZipSink
{
public:
    virtual HRESULT Write(const BYTE *Data, DWORD Size) = 0;
};

class CZip
{
public:
    CZip() : File(INVALID_HANDLE_VALUE) {}
    ~CZip() { Close(); }
    HRESULT Open(LPCWSTR Path);
    void Close();
    int Find(LPCWSTR Name) const;
    HRESULT Extract(int Index, ZipSink &Sink);
    HRESULT ReadAll(LPCWSTR Name, CBytes &Data, UINT64 Limit = 64 * 1024 * 1024);
    CArray<ZipEntry> Entries;

private:
    HRESULT ReadAt(UINT64 Offset, void *Data, DWORD Size);
    HANDLE File;
    UINT64 FileSize;
};

/* ---- xml.cpp: a small tree of an XML file, names without their prefix ---- */
class CXml
{
public:
    ~CXml();
    CStringW Name, Text;
    CStringList AttrNames, AttrValues;
    CArray<CXml *> Children;
    static HRESULT Parse(const CBytes &Data, CXml **Root);
    LPCWSTR Attr(LPCWSTR Name) const;                 /* Never NULL */
    CXml *Child(LPCWSTR Name) const;                  /* NULL if it isn't there */
    CStringW ChildText(LPCWSTR Name) const;
};

/* ---- verify.cpp: who signed it, and is every byte still theirs ---- */
struct Signature
{
    CStringW Publisher;
    BOOL Store;
    DWORD HashSize;
    BYTE BlockMap[64], ContentTypes[64];
};
HRESULT HashData(ALG_ID Algorithm, const void *Data, DWORD Size, BYTE *Hash, DWORD *HashSize);
HRESULT VerifySignature(const CBytes &P7x, Signature &Out);
BOOL SamePublisher(LPCWSTR One, LPCWSTR Two);

/* ---- manifest.cpp ---- */
struct Dependency { CStringW Name, Publisher; UINT64 MinVersion; };
struct AppProtocol { CStringW Name, Parameters; };
struct Application
{
    CStringW Id, Executable, DisplayName, Parameters;
    BOOL FullTrust, Listed;
    CStringList Aliases;
    CArray<AppProtocol> Protocols;
};
struct Manifest
{
    Manifest() : Version(0), MinOs(0), Arch(0), Framework(FALSE), Resource(FALSE), Optional(FALSE), Bundle(FALSE) {}
    CStringW Name, Publisher, ResourceId, DisplayName, PublisherName, Description, Logo;
    UINT64 Version, MinOs;
    UINT32 Arch;
    BOOL Framework, Resource, Optional, Bundle;
    CArray<Dependency> Dependencies;
    CArray<Application> Applications;
    CStringList Packages;                             /* A bundle: the application packages that fit this PC, best first */
    CStringW FullName() const, FamilyName() const, PublisherId() const;
};
HRESULT ReadManifest(const CBytes &Data, Manifest &Out);
UINT64 ParseVersion(LPCWSTR Text);
CStringW VersionText(UINT64 Version);
LPCWSTR ArchText(UINT32 Arch);

/* ---- store.cpp: the list of packages on this PC ---- */
enum { PKG_FRAMEWORK = 1, PKG_RESOURCE = 2, PKG_OPTIONAL = 4, PKG_BUNDLE = 8 };
struct PackageRecord
{
    CStringW FullName, Name, Publisher, Path, DisplayName, PublisherName, Description, Logo, BundleName;
    UINT64 Version, InstallTime;
    UINT32 Arch, Flags;
    INT32 SignatureKind;
    BOOL Registered;
    CStringW FamilyName() const, PublisherId() const;
};
HKEY OpenPackages(REGSAM Access);
BOOL LoadPackage(LPCWSTR FullName, PackageRecord &Out);
HRESULT SavePackage(const PackageRecord &Record);
void ForgetPackage(LPCWSTR FullName);
void ListPackages(CArray<PackageRecord> &List);
void ListProvisioned(CArray<PackageRecord> &List);
HRESULT SetProvisioned(LPCWSTR FamilyName, BOOL On);
CStringW PackagesFolder();

/* ---- deploy.cpp ---- */
enum JobKind { JOB_ADD, JOB_STAGE, JOB_REGISTER, JOB_REGISTER_FAMILY, JOB_REMOVE, JOB_PROVISION, JOB_DEPROVISION, JOB_NOTHING };
struct Job
{
    JobKind Kind;
    CStringW Source;                                  /* Address, full name or family name */
    CStringList Dependencies;
    BOOL AnyVersion;
};
struct JobResult
{
    JobResult() : hr(S_OK), Registered(FALSE) {}
    HRESULT hr;
    CStringW Text;
    BOOL Registered;
};
typedef void (*JobProgress)(void *Context, UINT32 Percent);
void RunJob(const Job &What, JobResult &Result, JobProgress Progress, void *Context);
HRESULT StartPackagedApp(LPCWSTR AppId, int Show);

/* ---- winrt.cpp, uri.cpp ---- */
HRESULT CreatePackageManager(IInspectable **Out);
HRESULT CreatePackageOptions(LPCWSTR ClassName, IInspectable **Out);
HRESULT CreateUriFactory(IUnknown **Out);
CStringW UriText(void *Uri);
extern HINSTANCE g_hInstance;
