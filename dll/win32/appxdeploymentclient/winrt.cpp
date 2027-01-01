/*
 * PROJECT:     PawOS app packages
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Windows.Management.Deployment.PackageManager and the objects it hands out
 */
#include "appx.h"
#include "object.h"
#include <sddl.h>

WINE_DEFAULT_DEBUG_CHANNEL(appx);

HRESULT NotThere(const char *Name)
{
    FIXME("%s isn't written yet\n", Name);
    return E_NOTIMPL;
}

/* ---- lists ----
 * IIterable<T>, IIterator<T> and IVector<T> look the same for every T that's an object or a text, only their
 * ids differ. Those ids are computed from the names of the types (SHA-1, the way the Windows Runtime says). */
static const GUID IterableUri = { 0xb0d63b78, 0x78ad, 0x5e31, { 0xb6, 0xd8, 0xe3, 0x2a, 0x0e, 0x16, 0xc4, 0x47 } };
static const GUID IteratorUri = { 0x1c157d0f, 0x5efe, 0x5cec, { 0xbb, 0xd6, 0x0c, 0x6c, 0xe9, 0xaf, 0x07, 0xa5 } };
static const GUID IterablePackage = { 0x69ad6aa7, 0x0c49, 0x5f27, { 0xa5, 0xeb, 0xef, 0x4d, 0x59, 0x46, 0x7b, 0x6d } };
static const GUID IteratorPackage = { 0x0217f069, 0x025c, 0x5ee6, { 0xa8, 0x7f, 0xe7, 0x82, 0xe3, 0xb6, 0x23, 0xae } };
static const GUID IterableUser = { 0x341348b9, 0x52c8, 0x5b57, { 0x9e, 0x91, 0xf1, 0x9f, 0x2a, 0x05, 0xb1, 0x88 } };
static const GUID IteratorUser = { 0x75660566, 0xae43, 0x5858, { 0xad, 0xa6, 0xd5, 0x7d, 0xda, 0xe9, 0x02, 0x77 } };
static const GUID IterableText = { 0xe2fcc7c1, 0x3bfc, 0x5a0b, { 0xb2, 0xb0, 0x72, 0xe7, 0x69, 0xd1, 0xcb, 0x7e } };
static const GUID IteratorText = { 0x8c304ebb, 0x6615, 0x50a4, { 0x88, 0x29, 0x87, 0x9e, 0xcd, 0x44, 0x32, 0x36 } };
static const GUID VectorUri = { 0x0d82bd8d, 0xfe62, 0x5d67, { 0xa7, 0xb9, 0x78, 0x86, 0xdd, 0x75, 0xbc, 0x4e } };
static const GUID VectorText = { 0x98b9acc1, 0x4b56, 0x532e, { 0xac, 0x73, 0x03, 0xd5, 0x29, 0x1c, 0xca, 0x90 } };
static const GUID VectorPackage = { 0xd1bb509e, 0x6989, 0x5c69, { 0xb1, 0xff, 0xd1, 0x70, 0x2f, 0xe8, 0xac, 0xa3 } };

struct ListIds { const GUID *Iterable, *Iterator, *Vector; BOOL Text; };
static const ListIds Uris = { &IterableUri, &IteratorUri, &VectorUri, FALSE };
static const ListIds Packages = { &IterablePackage, &IteratorPackage, &VectorPackage, FALSE };
static const ListIds Users = { &IterableUser, &IteratorUser, &IterableUser, FALSE };
static const ListIds Texts = { &IterableText, &IteratorText, &VectorText, TRUE };

struct IAnyIterable : public IInspectable
{
    STDMETHOD(First)(void **Out) = 0;
};
struct IAnyIterator : public IInspectable
{
    STDMETHOD(Current)(void **Out) = 0;
    STDMETHOD(HasCurrent)(boolean *Out) = 0;
    STDMETHOD(MoveNext)(boolean *Out) = 0;
    STDMETHOD(GetMany)(UINT32 Room, void **Items, UINT32 *Count) = 0;
};
struct IAnyVector : public IInspectable
{
    STDMETHOD(GetAt)(UINT32 Index, void **Out) = 0;
    STDMETHOD(Size)(UINT32 *Out) = 0;
    STDMETHOD(GetView)(void **Out) = 0;
    STDMETHOD(IndexOf)(void *Item, UINT32 *Index, boolean *Found) = 0;
    STDMETHOD(SetAt)(UINT32 Index, void *Item) = 0;
    STDMETHOD(InsertAt)(UINT32 Index, void *Item) = 0;
    STDMETHOD(RemoveAt)(UINT32 Index) = 0;
    STDMETHOD(Append)(void *Item) = 0;
    STDMETHOD(RemoveAtEnd)() = 0;
    STDMETHOD(Clear)() = 0;
    STDMETHOD(GetMany)(UINT32 Start, UINT32 Room, void **Items, UINT32 *Count) = 0;
    STDMETHOD(ReplaceAll)(UINT32 Count, void **Items) = 0;
};

class CList : public IAnyVector, public IAnyIterable
{
public:
    CList(const ListIds &Ids) : Ref(1), Ids(Ids) {}
    virtual ~CList() { Clear(); }
    RUNTIME_OBJECT("Windows.Foundation.Collections.IVector")
    void *Find(REFIID iid)
    {
        if (IsEqualGUID(iid, *Ids.Iterable))
            return static_cast<IAnyIterable *>(this);
        return IsBasic(iid) || IsEqualGUID(iid, *Ids.Vector) ? static_cast<IAnyVector *>(this) : NULL;
    }
    HRESULT Copy(void *Item, void **Out)
    {
        if (Ids.Text)
            return WindowsDuplicateString((HSTRING)Item, (HSTRING *)Out);
        if (Item)
            ((IUnknown *)Item)->AddRef();
        *Out = Item;
        return S_OK;
    }
    void Free(void *Item)
    {
        if (Ids.Text)
            WindowsDeleteString((HSTRING)Item);
        else if (Item)
            ((IUnknown *)Item)->Release();
    }
    /* Takes over the caller's reference */
    void AddOwned(void *Item) { Items.Add(Item); }

    STDMETHOD(GetAt)(UINT32 Index, void **Out)
    {
        *Out = NULL;
        return Index < Items.GetCount() ? Copy(Items[Index], Out) : E_BOUNDS;
    }
    STDMETHOD(Size)(UINT32 *Out) { *Out = (UINT32)Items.GetCount(); return S_OK; }
    STDMETHOD(GetView)(void **Out) { *Out = NULL; return NotThere("IVector.GetView"); }
    STDMETHOD(IndexOf)(void *Item, UINT32 *Index, boolean *Found)
    {
        *Index = 0;
        *Found = FALSE;
        for (size_t i = 0; i < Items.GetCount() && !*Found; i++)
        {
            INT32 Order = 0;
            if (Ids.Text)
                WindowsCompareStringOrdinal((HSTRING)Items[i], (HSTRING)Item, &Order);
            if (Ids.Text ? !Order : Items[i] == Item)
            {
                *Index = (UINT32)i;
                *Found = TRUE;
            }
        }
        return S_OK;
    }
    STDMETHOD(SetAt)(UINT32 Index, void *Item)
    {
        void *New;
        HRESULT hr;
        if (Index >= Items.GetCount())
            return E_BOUNDS;
        if (FAILED(hr = Copy(Item, &New)))
            return hr;
        Free(Items[Index]);
        Items[Index] = New;
        return S_OK;
    }
    STDMETHOD(InsertAt)(UINT32 Index, void *Item)
    {
        void *New;
        HRESULT hr;
        if (Index > Items.GetCount())
            return E_BOUNDS;
        if (SUCCEEDED(hr = Copy(Item, &New)))
            Items.InsertAt(Index, New);
        return hr;
    }
    STDMETHOD(RemoveAt)(UINT32 Index)
    {
        if (Index >= Items.GetCount())
            return E_BOUNDS;
        Free(Items[Index]);
        Items.RemoveAt(Index);
        return S_OK;
    }
    STDMETHOD(Append)(void *Item) { return InsertAt((UINT32)Items.GetCount(), Item); }
    STDMETHOD(RemoveAtEnd)() { return Items.GetCount() ? RemoveAt((UINT32)Items.GetCount() - 1) : E_BOUNDS; }
    STDMETHOD(Clear)()
    {
        for (size_t i = 0; i < Items.GetCount(); i++)
            Free(Items[i]);
        Items.RemoveAll();
        return S_OK;
    }
    STDMETHOD(GetMany)(UINT32 Start, UINT32 Room, void **Out, UINT32 *Count)
    {
        for (*Count = 0; *Count < Room && Start + *Count < Items.GetCount(); ++*Count)
            Copy(Items[Start + *Count], &Out[*Count]);
        return S_OK;
    }
    STDMETHOD(ReplaceAll)(UINT32 Count, void **New)
    {
        Clear();
        for (UINT32 i = 0; i < Count; i++)
            Append(New[i]);
        return S_OK;
    }
    STDMETHOD(First)(void **Out);

    LONG Ref;
    const ListIds &Ids;
    CArray<void *> Items;
};

class CIterator : public IAnyIterator
{
public:
    CIterator(CList *List) : Ref(1), List(List), At(0) { List->AddRef(); }
    virtual ~CIterator() { List->Release(); }
    RUNTIME_OBJECT("Windows.Foundation.Collections.IIterator")
    void *Find(REFIID iid)
    {
        return IsBasic(iid) || IsEqualGUID(iid, *List->Ids.Iterator) ? static_cast<IAnyIterator *>(this) : NULL;
    }
    STDMETHOD(Current)(void **Out) { return List->GetAt(At, Out); }
    STDMETHOD(HasCurrent)(boolean *Out) { *Out = At < List->Items.GetCount(); return S_OK; }
    STDMETHOD(MoveNext)(boolean *Out)
    {
        if (At >= List->Items.GetCount())
            return E_BOUNDS;
        At++;
        return HasCurrent(Out);
    }
    STDMETHOD(GetMany)(UINT32 Room, void **Out, UINT32 *Count)
    {
        HRESULT hr = List->GetMany(At, Room, Out, Count);
        At += *Count;
        return hr;
    }

private:
    LONG Ref;
    CList *List;
    UINT32 At;
};

HRESULT CList::First(void **Out)
{
    *Out = static_cast<IAnyIterator *>(new CIterator(this));
    return S_OK;
}

/* Reads anybody's list of addresses */
static void ReadUris(void *Object, CStringList &Out)
{
    CComPtr<IAnyIterable> List;
    CComPtr<IAnyIterator> Walk;
    boolean More = FALSE;

    if (!Object || FAILED(((IUnknown *)Object)->QueryInterface(IterableUri, (void **)&List)) || FAILED(List->First((void **)&Walk)) || !Walk)
        return;
    for (HRESULT hr = Walk->HasCurrent(&More); SUCCEEDED(hr) && More; hr = Walk->MoveNext(&More))
    {
        CComPtr<IUnknown> Uri;
        if (FAILED(Walk->Current((void **)&Uri)))
            break;
        Out.Add(UriText(Uri));
    }
}

/* ---- a package ---- */
class CPackage : public IPackage, public IPackage2, public IPackage3, public IPackage4, public IPackage8, public IPackageId, public IPackageStatus
{
    /* Windows has three objects here (package, id, status). One with a switch does the same. */
public:
    enum Face { PACKAGE, ID, STATUS };
    CPackage(const PackageRecord &Record, Face What) : Ref(1), Record(Record), What(What) {}
    virtual ~CPackage() {}
    RUNTIME_OBJECT("Windows.ApplicationModel.Package")
    void *Find(REFIID iid)
    {
        if (What == ID)
            return IsBasic(iid) || IsEqualGUID(iid, WIID_IPackageId) ? static_cast<IPackageId *>(this) : NULL;
        if (What == STATUS)
            return IsBasic(iid) || IsEqualGUID(iid, WIID_IPackageStatus) ? static_cast<IPackageStatus *>(this) : NULL;
        if (IsEqualGUID(iid, WIID_IPackage2)) return static_cast<IPackage2 *>(this);
        if (IsEqualGUID(iid, WIID_IPackage3)) return static_cast<IPackage3 *>(this);
        if (IsEqualGUID(iid, WIID_IPackage4)) return static_cast<IPackage4 *>(this);
        if (IsEqualGUID(iid, WIID_IPackage8)) return static_cast<IPackage8 *>(this);
        return IsBasic(iid) || IsEqualGUID(iid, WIID_IPackage) ? static_cast<IPackage *>(this) : NULL;
    }
    static HRESULT Give(boolean *Out, BOOL Value) { *Out = Value != 0; return S_OK; }

    /* IPackage */
    STDMETHOD(Id)(void **Out) { *Out = static_cast<IPackageId *>(new CPackage(Record, ID)); return S_OK; }
    STDMETHOD(IsFramework)(boolean *Out) { return Give(Out, Record.Flags & PKG_FRAMEWORK); }
    /* IPackage2 */
    STDMETHOD(DisplayName)(void **Out) { return ToH(Record.DisplayName, Out); }
    STDMETHOD(PublisherDisplayName)(void **Out) { return ToH(Record.PublisherName, Out); }
    STDMETHOD(Description)(void **Out) { return ToH(Record.Description, Out); }
    STDMETHOD(IsResourcePackage)(boolean *Out) { return Give(Out, Record.Flags & PKG_RESOURCE); }
    STDMETHOD(IsBundle)(boolean *Out) { return Give(Out, Record.Flags & PKG_BUNDLE); }
    STDMETHOD(IsDevelopmentMode)(boolean *Out) { return Give(Out, FALSE); }
    /* IPackage3 */
    STDMETHOD(Status)(void **Out) { *Out = static_cast<IPackageStatus *>(new CPackage(Record, STATUS)); return S_OK; }
    STDMETHOD(InstalledDate)(INT64 *Out) { *Out = Record.InstallTime; return S_OK; }
    /* IPackage4 */
    STDMETHOD(SignatureKind)(INT32 *Out) { *Out = Record.SignatureKind; return S_OK; }
    STDMETHOD(IsOptional)(boolean *Out) { return Give(Out, Record.Flags & PKG_OPTIONAL); }
    /* IPackage8 */
    STDMETHOD(InstalledPath)(void **Out) { return ToH(Record.Path, Out); }
    STDMETHOD(EffectivePath)(void **Out) { return ToH(Record.Path, Out); }
    STDMETHOD(MutablePath)(void **Out) { return ToH(L"", Out); }
    STDMETHOD(EffectiveExternalPath)(void **Out) { return ToH(L"", Out); }
    STDMETHOD(MachineExternalPath)(void **Out) { return ToH(L"", Out); }
    STDMETHOD(UserExternalPath)(void **Out) { return ToH(L"", Out); }
    STDMETHOD(IsStub)(boolean *Out) { return Give(Out, FALSE); }
    /* IPackageId */
    STDMETHOD(Name)(void **Out) { return ToH(Record.Name, Out); }
    STDMETHOD(Version)(WinRTPackageVersion *Out)
    {
        Out->Major = (UINT16)(Record.Version >> 48);
        Out->Minor = (UINT16)(Record.Version >> 32);
        Out->Build = (UINT16)(Record.Version >> 16);
        Out->Revision = (UINT16)Record.Version;
        return S_OK;
    }
    STDMETHOD(Architecture)(INT32 *Out) { *Out = Record.Arch; return S_OK; }
    STDMETHOD(ResourceId)(void **Out)
    {
        CStringW Text = Record.FullName.Left(Record.FullName.ReverseFind('_'));
        return ToH(Text.Mid(Text.ReverseFind('_') + 1), Out);
    }
    STDMETHOD(Publisher)(void **Out) { return ToH(Record.Publisher, Out); }
    STDMETHOD(PublisherId)(void **Out) { return ToH(Record.PublisherId(), Out); }
    STDMETHOD(FullName)(void **Out) { return ToH(Record.FullName, Out); }
    STDMETHOD(FamilyName)(void **Out) { return ToH(Record.FamilyName(), Out); }
    /* IPackageStatus */
    STDMETHOD(VerifyIsOK)(boolean *Out) { return Give(Out, PathIsDirectoryW(Record.Path)); }
    STDMETHOD(NotAvailable)(boolean *Out) { return Give(Out, !PathIsDirectoryW(Record.Path)); }
    STDMETHOD(PackageOffline)(boolean *Out) { return Give(Out, FALSE); }
    STDMETHOD(DataOffline)(boolean *Out) { return Give(Out, FALSE); }
    STDMETHOD(Disabled)(boolean *Out) { return Give(Out, FALSE); }
    STDMETHOD(NeedsRemediation)(boolean *Out) { return Give(Out, FALSE); }
    STDMETHOD(LicenseIssue)(boolean *Out) { return Give(Out, FALSE); }
    STDMETHOD(Modified)(boolean *Out) { return Give(Out, FALSE); }
    STDMETHOD(Tampered)(boolean *Out) { return Give(Out, FALSE); }
    STDMETHOD(DependencyIssue)(boolean *Out) { return Give(Out, FALSE); }
    STDMETHOD(Servicing)(boolean *Out) { return Give(Out, FALSE); }
    STDMETHOD(DeploymentInProgress)(boolean *Out) { return Give(Out, FALSE); }

private:
    LONG Ref;
    PackageRecord Record;
    Face What;
};

/* Who has a package: here that's always everybody, told as the person who asks */
class CUser : public IPackageUserInformation
{
public:
    CUser(BOOL Registered) : Ref(1), Registered(Registered) {}
    virtual ~CUser() {}
    RUNTIME_OBJECT("Windows.Management.Deployment.PackageUserInformation")
    void *Find(REFIID iid)
    {
        return IsBasic(iid) || IsEqualGUID(iid, WIID_IPackageUserInformation) ? static_cast<IPackageUserInformation *>(this) : NULL;
    }
    STDMETHOD(UserSecurityId)(void **Out)
    {
        CStringW Text = L"S-1-5-18";
        BYTE Buffer[256];
        DWORD Size = sizeof(Buffer);
        HANDLE Token;
        LPWSTR Sid;
        if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        {
            if (GetTokenInformation(Token, TokenUser, Buffer, Size, &Size) && ConvertSidToStringSidW(((TOKEN_USER *)Buffer)->User.Sid, &Sid))
            {
                Text = Sid;
                LocalFree(Sid);
            }
            CloseHandle(Token);
        }
        return ToH(Text, Out);
    }
    STDMETHOD(InstallState)(INT32 *Out) { *Out = Registered ? 2 : 1; return S_OK; }

private:
    LONG Ref;
    BOOL Registered;
};

/* ---- a job that runs, and how it ended ---- */
class CResult : public IDeploymentResult, public IDeploymentResult2
{
public:
    CResult(const JobResult &Result) : Ref(1), Result(Result) { CoCreateGuid(&Activity); }
    virtual ~CResult() {}
    RUNTIME_OBJECT("Windows.Management.Deployment.DeploymentResult")
    void *Find(REFIID iid)
    {
        if (IsEqualGUID(iid, WIID_IDeploymentResult2)) return static_cast<IDeploymentResult2 *>(this);
        return IsBasic(iid) || IsEqualGUID(iid, WIID_IDeploymentResult) ? static_cast<IDeploymentResult *>(this) : NULL;
    }
    STDMETHOD(ErrorText)(void **Out) { return ToH(Result.Text, Out); }
    STDMETHOD(ActivityId)(GUID *Out) { *Out = Activity; return S_OK; }
    STDMETHOD(ExtendedErrorCode)(HRESULT *Out) { *Out = Result.hr; return S_OK; }
    STDMETHOD(IsRegistered)(boolean *Out) { *Out = Result.Registered != 0; return S_OK; }

private:
    LONG Ref;
    JobResult Result;
    GUID Activity;
};

static const GUID IID_Operation = { 0x5a97aab7, 0xb6ea, 0x55ac, { 0xa5, 0xdc, 0xd5, 0xb1, 0x64, 0xd9, 0x4e, 0x94 } };
static const GUID IID_AsyncInfo = { 0x00000036, 0x0000, 0x0000, { 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };

struct WinRTProgress { INT32 State; UINT32 Percent; };
struct IOperation;
struct IProgressHandler : public IUnknown { STDMETHOD(Invoke)(IOperation *Operation, WinRTProgress Progress) = 0; };
struct ICompletedHandler : public IUnknown { STDMETHOD(Invoke)(IOperation *Operation, INT32 Status) = 0; };
struct IOperation : public IInspectable
{
    STDMETHOD(put_Progress)(IProgressHandler *Handler) = 0;
    STDMETHOD(get_Progress)(IProgressHandler **Handler) = 0;
    STDMETHOD(put_Completed)(ICompletedHandler *Handler) = 0;
    STDMETHOD(get_Completed)(ICompletedHandler **Handler) = 0;
    STDMETHOD(GetResults)(void **Result) = 0;
};
struct IAsyncInfoShape : public IInspectable
{
    STDMETHOD(get_Id)(UINT32 *Id) = 0;
    STDMETHOD(get_Status)(INT32 *Status) = 0;
    STDMETHOD(get_ErrorCode)(HRESULT *Error) = 0;
    STDMETHOD(Cancel)() = 0;
    STDMETHOD(Close)() = 0;
};

class COperation : public IOperation, public IAsyncInfoShape
{
public:
    COperation(const Job &What) : Ref(1), What(What), State(0) { InitializeCriticalSection(&Lock); Id = InterlockedIncrement(&LastId); }
    virtual ~COperation() { DeleteCriticalSection(&Lock); }
    RUNTIME_OBJECT("Windows.Foundation.IAsyncOperationWithProgress")
    void *Find(REFIID iid)
    {
        if (IsEqualGUID(iid, IID_AsyncInfo)) return static_cast<IAsyncInfoShape *>(this);
        return IsBasic(iid) || IsEqualGUID(iid, IID_Operation) ? static_cast<IOperation *>(this) : NULL;
    }
    HRESULT Start(void **Out)
    {
        AddRef();
        HANDLE Thread = CreateThread(NULL, 0, Run, this, 0, NULL);
        if (!Thread)
        {
            Release();
            return HRESULT_FROM_WIN32(GetLastError());
        }
        CloseHandle(Thread);
        *Out = static_cast<IOperation *>(this);
        return S_OK;
    }

    STDMETHOD(put_Progress)(IProgressHandler *Handler) { EnterCriticalSection(&Lock); OnProgress = Handler; LeaveCriticalSection(&Lock); return S_OK; }
    STDMETHOD(get_Progress)(IProgressHandler **Handler) { *Handler = OnProgress; if (*Handler) (*Handler)->AddRef(); return S_OK; }
    STDMETHOD(put_Completed)(ICompletedHandler *Handler)
    {
        EnterCriticalSection(&Lock);
        BOOL Ended = State != 0;
        OnCompleted = Handler;
        LeaveCriticalSection(&Lock);
        if (Ended && Handler)
            Handler->Invoke(this, State);
        return S_OK;
    }
    STDMETHOD(get_Completed)(ICompletedHandler **Handler) { *Handler = OnCompleted; if (*Handler) (*Handler)->AddRef(); return S_OK; }
    STDMETHOD(GetResults)(void **Out)
    {
        *Out = NULL;
        if (!State)
            return E_ILLEGAL_METHOD_CALL;
        *Out = static_cast<IDeploymentResult *>(new CResult(Result));
        return S_OK;
    }
    STDMETHOD(get_Id)(UINT32 *Out) { *Out = Id; return S_OK; }
    STDMETHOD(get_Status)(INT32 *Out) { *Out = State; return S_OK; }
    STDMETHOD(get_ErrorCode)(HRESULT *Out) { *Out = State ? Result.hr : S_OK; return S_OK; }
    STDMETHOD(Cancel)() { return S_OK; }    /* Too late: it finishes */
    STDMETHOD(Close)() { return S_OK; }

private:
    static void Progress(void *Context, UINT32 Percent)
    {
        COperation *This = (COperation *)Context;
        CComPtr<IProgressHandler> Handler;
        EnterCriticalSection(&This->Lock);
        Handler = This->OnProgress;
        LeaveCriticalSection(&This->Lock);
        WinRTProgress Now = { 1, Percent };
        if (Handler)
            Handler->Invoke(This, Now);
    }
    static DWORD WINAPI Run(void *Context)
    {
        COperation *This = (COperation *)Context;
        CComPtr<ICompletedHandler> Handler;
        HRESULT Init = CoInitializeEx(NULL, COINIT_MULTITHREADED);

        RunJob(This->What, This->Result, Progress, This);
        EnterCriticalSection(&This->Lock);
        This->State = SUCCEEDED(This->Result.hr) ? 1 : 3;
        Handler = This->OnCompleted;
        LeaveCriticalSection(&This->Lock);
        if (Handler)
            Handler->Invoke(This, This->State);
        Handler.Release();
        This->Release();
        if (SUCCEEDED(Init))
            CoUninitialize();
        return 0;
    }

    static LONG LastId;
    LONG Ref;
    UINT32 Id;
    Job What;
    JobResult Result;
    volatile INT32 State;       /* 0 runs, 1 worked, 3 failed */
    CRITICAL_SECTION Lock;
    CComPtr<IProgressHandler> OnProgress;
    CComPtr<ICompletedHandler> OnCompleted;
};
LONG COperation::LastId;

static HRESULT StartJob(JobKind Kind, const CStringW &Source, void *Dependencies, BOOL AnyVersion, void **Out)
{
    Job What;
    if (!Out)
        return E_POINTER;
    *Out = NULL;
    What.Kind = Kind;
    What.Source = Source;
    What.AnyVersion = AnyVersion;
    ReadUris(Dependencies, What.Dependencies);
    if (Kind != JOB_NOTHING && Source.IsEmpty())
        return E_INVALIDARG;
    COperation *Operation = new COperation(What);
    HRESULT hr = Operation->Start(Out);
    if (FAILED(hr))
        Operation->Release();
    return hr;
}

/* ---- options ---- */
#define OPTION(NAME) \
    STDMETHOD(NAME)(boolean *Out) { *Out = m_##NAME; return S_OK; } \
    STDMETHOD(Set##NAME)(boolean Value) { m_##NAME = Value; return S_OK; } \
    boolean m_##NAME
#define LIST(NAME, IDS) \
    STDMETHOD(NAME)(void **Out) \
    { \
        if (!m_##NAME) m_##NAME.Attach(new CList(IDS)); \
        m_##NAME.p->AddRef(); \
        *Out = static_cast<IAnyVector *>(m_##NAME.p); \
        return S_OK; \
    } \
    CComPtr<CList> m_##NAME

template <class BASE, const GUID *IIDP>
class COptions : public BASE
{
public:
    COptions(LPCWSTR ClassName) : m_DeveloperMode(0), m_ForceUpdateFromAnyVersion(0), m_InstallAllResources(0), m_StageInPlace(0),
        m_AllowUnsigned(0), m_ForceAppShutdown(0), m_ForceTargetAppShutdown(0), m_RequiredContentGroupOnly(0), m_RetainFilesOnFailure(0),
        m_DeferRegistrationWhenPackagesAreInUse(0), Ref(1), ClassName(ClassName) {}
    virtual ~COptions() {}
    RUNTIME_OBJECT("Windows.Management.Deployment.AddPackageOptions")
    void *Find(REFIID iid) { return IsBasic(iid) || IsEqualGUID(iid, *IIDP) ? static_cast<BASE *>(this) : NULL; }
    LIST(DependencyPackageUris, Uris);
    LIST(OptionalPackageFamilyNames, Texts);
    LIST(OptionalPackageUris, Uris);
    LIST(RelatedPackageUris, Uris);
    OPTION(DeveloperMode);
    OPTION(ForceUpdateFromAnyVersion);
    OPTION(InstallAllResources);
    OPTION(StageInPlace);
    OPTION(AllowUnsigned);
    OPTION(ForceAppShutdown);
    OPTION(ForceTargetAppShutdown);
    OPTION(RequiredContentGroupOnly);
    OPTION(RetainFilesOnFailure);
    OPTION(DeferRegistrationWhenPackagesAreInUse);

private:
    LONG Ref;
    LPCWSTR ClassName;
};
typedef COptions<IAddPackageOptions, &WIID_IAddPackageOptions> CAddOptions;
typedef COptions<IStagePackageOptions, &WIID_IStagePackageOptions> CStageOptions;
typedef COptions<IRegisterPackageOptions, &WIID_IRegisterPackageOptions> CRegisterOptions;

HRESULT CreatePackageOptions(LPCWSTR ClassName, IInspectable **Out)
{
    if (!wcscmp(ClassName, L"Windows.Management.Deployment.AddPackageOptions"))
        *Out = new CAddOptions(L"AddPackageOptions");
    else if (!wcscmp(ClassName, L"Windows.Management.Deployment.StagePackageOptions"))
        *Out = new CStageOptions(L"StagePackageOptions");
    else
        *Out = new CRegisterOptions(L"RegisterPackageOptions");
    return S_OK;
}

template <class OPTIONS>
static HRESULT StartWithOptions(JobKind Kind, const GUID &iid, void *Uri, void *Object, void **Out)
{
    CComPtr<OPTIONS> Options;
    CComPtr<IUnknown> Dependencies;
    boolean AnyVersion = FALSE;
    if (Object && SUCCEEDED(((IUnknown *)Object)->QueryInterface(iid, (void **)&Options)))
    {
        Options->DependencyPackageUris((void **)&Dependencies);
        Options->ForceUpdateFromAnyVersion(&AnyVersion);
    }
    return StartJob(Kind, UriText(Uri), Dependencies, AnyVersion, Out);
}

/* ---- the manager ---- */
#define ANY_VERSION 0x40000             /* DeploymentOptions.ForceUpdateFromAnyVersion */
#define TYPE_MAIN 1                     /* PackageTypes */
#define TYPE_FRAMEWORK 2
#define TYPE_RESOURCE 4
#define TYPE_BUNDLE 8
#define TYPE_OPTIONAL 32
#define TYPE_USUAL (TYPE_MAIN | TYPE_FRAMEWORK)

class CManager : public IPackageManager, public IPackageManager2, public IPackageManager3, public IPackageManager4, public IPackageManager5,
    public IPackageManager6, public IPackageManager7, public IPackageManager8, public IPackageManager9, public IPackageManager10,
    public IPackageManager11, public IPackageManager12
{
public:
    CManager() : Ref(1) {}
    virtual ~CManager() {}
    RUNTIME_OBJECT("Windows.Management.Deployment.PackageManager")
    void *Find(REFIID iid)
    {
#define FACE(NAME) if (IsEqualGUID(iid, WIID_##NAME)) return static_cast<NAME *>(this)
        FACE(IPackageManager2); FACE(IPackageManager3); FACE(IPackageManager4); FACE(IPackageManager5); FACE(IPackageManager6);
        FACE(IPackageManager7); FACE(IPackageManager8); FACE(IPackageManager9); FACE(IPackageManager10); FACE(IPackageManager11);
        FACE(IPackageManager12);
        return IsBasic(iid) || IsEqualGUID(iid, WIID_IPackageManager) ? static_cast<IPackageManager *>(this) : NULL;
    }

    /* Empty texts mean "any". Only installed ones if a person is named. */
    static HRESULT Search(const CArray<PackageRecord> &All, UINT32 Types, BOOL Installed, const CStringW &Name, const CStringW &Publisher,
                          const CStringW &Family, void **Out)
    {
        CList *List = new CList(Packages);
        for (size_t i = 0; i < All.GetCount(); i++)
        {
            const PackageRecord &r = All[i];
            UINT32 Type = r.Flags & PKG_BUNDLE ? TYPE_BUNDLE : r.Flags & PKG_RESOURCE ? TYPE_RESOURCE :
                          r.Flags & PKG_FRAMEWORK ? TYPE_FRAMEWORK : r.Flags & PKG_OPTIONAL ? TYPE_OPTIONAL : TYPE_MAIN;
            if (!(Type & Types) || (Installed && !r.Registered) || (!Name.IsEmpty() && r.Name.CompareNoCase(Name)) ||
                (!Publisher.IsEmpty() && r.Publisher != Publisher) || (!Family.IsEmpty() && r.FamilyName().CompareNoCase(Family)))
                continue;
            List->AddOwned(static_cast<IPackage *>(new CPackage(r, CPackage::PACKAGE)));
        }
        *Out = static_cast<IAnyIterable *>(List);
        return S_OK;
    }
    static HRESULT Search(UINT32 Types, BOOL Installed, void *Name, void *Publisher, void *Family, void **Out)
    {
        CArray<PackageRecord> All;
        ListPackages(All);
        return Search(All, Types ? Types : TYPE_USUAL, Installed, FromH(Name), FromH(Publisher), FromH(Family), Out);
    }
    static HRESULT One(void *Name, BOOL Installed, void **Out)
    {
        PackageRecord Record;
        *Out = NULL;
        if (LoadPackage(FromH(Name), Record) && (Record.Registered || !Installed))
            *Out = static_cast<IPackage *>(new CPackage(Record, CPackage::PACKAGE));
        return S_OK;
    }

    /* IPackageManager */
    STDMETHOD(AddPackageAsync)(void *Uri, void *Needs, UINT32 Options, void **Out) { return StartJob(JOB_ADD, UriText(Uri), Needs, Options & ANY_VERSION, Out); }
    STDMETHOD(UpdatePackageAsync)(void *Uri, void *Needs, UINT32 Options, void **Out) { return StartJob(JOB_ADD, UriText(Uri), Needs, Options & ANY_VERSION, Out); }
    STDMETHOD(RemovePackageAsync)(void *Name, void **Out) { return StartJob(JOB_REMOVE, FromH(Name), NULL, FALSE, Out); }
    STDMETHOD(StagePackageAsync)(void *Uri, void *Needs, void **Out) { return StartJob(JOB_STAGE, UriText(Uri), Needs, FALSE, Out); }
    STDMETHOD(FindPackages)(void **Out) { return Search(0, FALSE, NULL, NULL, NULL, Out); }
    STDMETHOD(FindPackagesByUserSecurityId)(void *, void **Out) { return Search(0, TRUE, NULL, NULL, NULL, Out); }
    STDMETHOD(FindPackagesByNamePublisher)(void *Name, void *Publisher, void **Out) { return Search(0, FALSE, Name, Publisher, NULL, Out); }
    STDMETHOD(FindPackagesByUserSecurityIdNamePublisher)(void *, void *Name, void *Publisher, void **Out) { return Search(0, TRUE, Name, Publisher, NULL, Out); }
    STDMETHOD(FindUsers)(void *Name, void **Out)
    {
        PackageRecord Record;
        CList *List = new CList(Users);
        if (LoadPackage(FromH(Name), Record))
            List->AddOwned(static_cast<IPackageUserInformation *>(new CUser(Record.Registered)));
        *Out = static_cast<IAnyIterable *>(List);
        return S_OK;
    }
    STDMETHOD(FindPackageByPackageFullName)(void *Name, void **Out) { return One(Name, FALSE, Out); }
    STDMETHOD(CleanupPackageForUserAsync)(void *, void *, void **Out) { return StartJob(JOB_NOTHING, L"", NULL, FALSE, Out); }
    STDMETHOD(FindPackagesByPackageFamilyName)(void *Family, void **Out) { return Search(0, FALSE, NULL, NULL, Family, Out); }
    STDMETHOD(FindPackagesByUserSecurityIdPackageFamilyName)(void *, void *Family, void **Out) { return Search(0, TRUE, NULL, NULL, Family, Out); }
    STDMETHOD(FindPackageByUserSecurityIdPackageFullName)(void *, void *Name, void **Out) { return One(Name, TRUE, Out); }

    /* IPackageManager2 */
    STDMETHOD(RemovePackageWithOptionsAsync)(void *Name, UINT32, void **Out) { return StartJob(JOB_REMOVE, FromH(Name), NULL, FALSE, Out); }
    STDMETHOD(StagePackageWithOptionsAsync)(void *Uri, void *Needs, UINT32 Options, void **Out) { return StartJob(JOB_STAGE, UriText(Uri), Needs, Options & ANY_VERSION, Out); }
    STDMETHOD(RegisterPackageByFullNameAsync)(void *Name, void *, UINT32, void **Out) { return StartJob(JOB_REGISTER, FromH(Name), NULL, FALSE, Out); }
    STDMETHOD(FindPackagesWithPackageTypes)(UINT32 Types, void **Out) { return Search(Types, FALSE, NULL, NULL, NULL, Out); }
    STDMETHOD(FindPackagesByUserSecurityIdWithPackageTypes)(void *, UINT32 Types, void **Out) { return Search(Types, TRUE, NULL, NULL, NULL, Out); }
    STDMETHOD(FindPackagesByNamePublisherWithPackageTypes)(void *Name, void *Publisher, UINT32 Types, void **Out) { return Search(Types, FALSE, Name, Publisher, NULL, Out); }
    STDMETHOD(FindPackagesByUserSecurityIdNamePublisherWithPackageTypes)(void *, void *Name, void *Publisher, UINT32 Types, void **Out) { return Search(Types, TRUE, Name, Publisher, NULL, Out); }
    STDMETHOD(FindPackagesByPackageFamilyNameWithPackageTypes)(void *Family, UINT32 Types, void **Out) { return Search(Types, FALSE, NULL, NULL, Family, Out); }
    STDMETHOD(FindPackagesByUserSecurityIdPackageFamilyNameWithPackageTypes)(void *, void *Family, UINT32 Types, void **Out) { return Search(Types, TRUE, NULL, NULL, Family, Out); }
    STDMETHOD(StageUserDataAsync)(void *, void **Out) { return StartJob(JOB_NOTHING, L"", NULL, FALSE, Out); }

    /* IPackageManager5, 6, 8, 9, 10 */
    STDMETHOD(RegisterPackageByFamilyNameAndOptionalPackagesAsync)(void *Family, void *, UINT32, void *, void *, void **Out) { return StartJob(JOB_REGISTER_FAMILY, FromH(Family), NULL, FALSE, Out); }
    STDMETHOD(ProvisionPackageForAllUsersAsync)(void *Family, void **Out) { return StartJob(JOB_PROVISION, FromH(Family), NULL, FALSE, Out); }
    STDMETHOD(ProvisionPackageForAllUsersWithOptionsAsync)(void *Family, void *, void **Out) { return StartJob(JOB_PROVISION, FromH(Family), NULL, FALSE, Out); }
    STDMETHOD(DeprovisionPackageForAllUsersAsync)(void *Family, void **Out) { return StartJob(JOB_DEPROVISION, FromH(Family), NULL, FALSE, Out); }
    STDMETHOD(FindProvisionedPackages)(void **Out)
    {
        /* This one gives back a vector, not just something to walk through */
        CArray<PackageRecord> All;
        ListProvisioned(All);
        void *List;
        HRESULT hr = Search(All, ~0u, FALSE, L"", L"", L"", &List);
        *Out = static_cast<IAnyVector *>(static_cast<CList *>((IAnyIterable *)List));
        return hr;
    }
    STDMETHOD(AddPackageByUriAsync)(void *Uri, void *Options, void **Out) { return StartWithOptions<IAddPackageOptions>(JOB_ADD, WIID_IAddPackageOptions, Uri, Options, Out); }
    STDMETHOD(StagePackageByUriAsync)(void *Uri, void *Options, void **Out) { return StartWithOptions<IStagePackageOptions>(JOB_STAGE, WIID_IStagePackageOptions, Uri, Options, Out); }
    STDMETHOD(SetPackageStubPreference)(void *, INT32) { return S_OK; }
    STDMETHOD(GetPackageStubPreference)(void *, INT32 *Out) { *Out = 0; return S_OK; }

    /* IPackageManager12 */
    STDMETHOD(IsPackageRemovalPending)(void *, boolean *Out) { *Out = FALSE; return S_OK; }
    STDMETHOD(IsPackageRemovalPendingForUser)(void *, void *, boolean *Out) { *Out = FALSE; return S_OK; }

private:
    LONG Ref;
};

HRESULT CreatePackageManager(IInspectable **Out)
{
    *Out = static_cast<IPackageManager *>(new CManager);
    return S_OK;
}
