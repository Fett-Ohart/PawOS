/*
 * PROJECT:     PawOS Task Scheduler for programs (taskschd.dll)
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The DLL itself, registration, and what all objects share
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "precomp.h"

WINE_DEFAULT_DEBUG_CHANNEL(taskschd);

HINSTANCE g_hInstance;
LONG g_Objects;

const IID IID_PawPart = { 0x5d1f7a91, 0x6c1e, 0x4f0b, { 0x9d, 0x5a, 0x70, 0x61, 0x77, 0x74, 0x73, 0x6b } };

/* Names for scripts **********************************************************/

static ITypeLib *g_TypeLib;

/* Outside: as programs expect it. Else the one with the real functions, which can call them. */
HRESULT
GetTypeInfoOf(REFIID riid, ITypeInfo **Info, BOOL Outside)
{
    WCHAR Path[MAX_PATH];
    ITypeInfo *Real;
    ITypeLib *Lib;
    TYPEATTR *Attr;
    HREFTYPE Ref;
    BOOL Twin;
    HRESULT hr;

    if (!g_TypeLib)
    {
        if (!GetModuleFileNameW(g_hInstance, Path, _countof(Path)))
            return E_FAIL;
        hr = LoadTypeLibEx(Path, REGKIND_NONE, &Lib);
        if (FAILED(hr))
        {
            ERR("LoadTypeLibEx failed %08lx\n", hr);
            return hr;
        }
        if (InterlockedCompareExchangePointer((void **)&g_TypeLib, Lib, NULL))
            Lib->Release();
    }
    hr = g_TypeLib->GetTypeInfoOfGuid(riid, Info);
    if (FAILED(hr) || Outside)
        return hr;
    hr = (*Info)->GetTypeAttr(&Attr);
    if (FAILED(hr))
        return S_OK;
    Twin = Attr->typekind == TKIND_DISPATCH && (Attr->wTypeFlags & TYPEFLAG_FDUAL);
    (*Info)->ReleaseTypeAttr(Attr);
    if (Twin && SUCCEEDED((*Info)->GetRefTypeOfImplType((UINT)-1, &Ref)) &&
        SUCCEEDED((*Info)->GetRefTypeInfo(Ref, &Real)))
    {
        (*Info)->Release();
        *Info = Real;
    }
    return S_OK;
}

/* Reading and writing the tree ***********************************************/

PCWSTR
CPart::Join(WCHAR (&Path)[128], PCWSTR Sub)
{
    StringCchPrintfW(Path, _countof(Path), *m_Prefix && *Sub ? L"%s/%s" : L"%s%s", m_Prefix, Sub);
    return Path;
}

HRESULT
TextOut(PCWSTR Text, BSTR *Out)
{
    if (!Out)
        return E_POINTER;
    *Out = Text ? SysAllocString(Text) : NULL;
    return Text && !*Out ? E_OUTOFMEMORY : S_OK;
}

HRESULT
CPart::GetText(PCWSTR Sub, BSTR *Out, PCWSTR Default)
{
    PTASKNODE Node = Find(Sub);
    PCWSTR Text = Node ? TaskNode_Get(Node, NULL) : NULL;

    return TextOut(Text ? Text : Default, Out);
}

HRESULT
CPart::PutText(PCWSTR Sub, BSTR In)
{
    PTASKNODE Node;

    if (!In)
    {
        Node = Find(Sub);
        if (Node)
            TaskNode_Remove(Node);
        return S_OK;
    }
    Node = Make(Sub);
    return Node && TaskNode_Set(Node, NULL, In) ? S_OK : E_OUTOFMEMORY;
}

HRESULT
CPart::GetFlag(PCWSTR Sub, VARIANT_BOOL *Out, BOOL Default)
{
    PTASKNODE Node = Find(Sub);

    if (!Out)
        return E_POINTER;
    *Out = (Node ? TaskNode_GetBool(Node, NULL, Default) : Default) ? VARIANT_TRUE : VARIANT_FALSE;
    return S_OK;
}

HRESULT
CPart::PutFlag(PCWSTR Sub, VARIANT_BOOL In)
{
    PTASKNODE Node = Make(Sub);

    return Node && TaskNode_SetBool(Node, NULL, In != VARIANT_FALSE) ? S_OK : E_OUTOFMEMORY;
}

HRESULT
CPart::PutNumber(PCWSTR Sub, LONG In, LONG Min, LONG Max)
{
    PTASKNODE Node;

    if (In < Min || In > Max)
        return E_INVALIDARG;
    Node = Make(Sub);
    return Node && TaskNode_SetInt(Node, NULL, In) ? S_OK : E_OUTOFMEMORY;
}

HRESULT
CPart::GetWord(PCWSTR Sub, const WORDS *Words, LONG *Out, LONG Default)
{
    PTASKNODE Node = Find(Sub);
    PCWSTR Text = Node ? TaskNode_Get(Node, NULL) : NULL;

    *Out = Default;
    for (; Text && Words->Text; ++Words)
    {
        if (!wcscmp(Words->Text, Text))
            *Out = Words->Value;
    }
    return S_OK;
}

HRESULT
CPart::PutWord(PCWSTR Sub, const WORDS *Words, LONG In)
{
    for (; Words->Text; ++Words)
    {
        if (Words->Value == In)
            return PutText(Sub, *Words->Text ? (BSTR)Words->Text : NULL);
    }
    return E_INVALIDARG;
}

HRESULT
CPart::GetAttr(PCWSTR Name, BSTR *Out)
{
    PTASKNODE Node = Find();

    return TextOut(Node ? TaskNode_GetAttr(Node, Name) : NULL, Out);
}

HRESULT
CPart::PutAttr(PCWSTR Name, BSTR In)
{
    PTASKNODE Node = Make();

    return Node && TaskNode_SetAttr(Node, Name, In) ? S_OK : E_OUTOFMEMORY;
}

HRESULT
CPart::GetXml(BSTR *Out)
{
    PTASKNODE Node = Make();
    PWSTR Text;
    HRESULT hr;

    if (!Out)
        return E_POINTER;
    *Out = NULL;
    Text = Node ? TaskXml_Write(Node) : NULL;
    if (!Text)
        return E_OUTOFMEMORY;
    hr = TextOut(Text, Out);
    TaskMem_Free(Text);
    return hr;
}

HRESULT
CPart::PutXml(BSTR In)
{
    PTASKNODE New, Node = Make();
    HRESULT hr;

    if (!In)
        return E_INVALIDARG;
    if (!Node)
        return E_OUTOFMEMORY;
    hr = TaskXml_Parse(In, &New, NULL, NULL);
    if (FAILED(hr))
        return hr;
    hr = wcscmp(New->Name, Node->Name) ? SCHED_E_UNEXPECTEDNODE : CopyFrom(New);
    TaskNode_Release(New);
    return hr;
}

HRESULT
CPart::CopyFrom(PTASKNODE Other)
{
    PTASKNODE Node = Make(), Copy, Child;
    PTASKATTR Attr;

    if (!Node)
        return E_OUTOFMEMORY;
    if (Other == Node)
        return S_OK;
    TaskNode_Clear(Node);
    if (!Other)
        return S_OK;
    for (Attr = Other->Attr; Attr; Attr = Attr->Next)
        TaskNode_SetAttr(Node, Attr->Name, Attr->Value);
    if (Other->Text)
        TaskNode_Set(Node, NULL, Other->Text);
    for (Child = Other->Child; Child; Child = Child->Next)
    {
        Copy = TaskNode_Clone(Child);
        if (!Copy)
            return E_OUTOFMEMORY;
        TaskNode_Append(Node, Copy);
        TaskNode_Release(Copy);
    }
    return S_OK;
}

HRESULT
CPart::CopyFrom(IUnknown *Other)
{
    CPart *Part;

    if (!Other)
        return E_INVALIDARG;
    if (FAILED(Other->QueryInterface(IID_PawPart, (void **)&Part)))
        return E_INVALIDARG;    /* not one of ours */
    return CopyFrom(Part->Find());
}

HRESULT
IndexFrom(const VARIANT *Index, LONG *Out)
{
    VARIANT Number;
    HRESULT hr;

    VariantInit(&Number);
    hr = VariantChangeType(&Number, Index, 0, VT_I4);
    if (FAILED(hr))
        return E_INVALIDARG;
    *Out = V_I4(&Number);
    return S_OK;
}

/* For Each *******************************************************************/

class CEnum : public IEnumVARIANT
{
public:
    static void *operator new(size_t Size) throw() { return TaskMem_Alloc(Size); }
    static void operator delete(void *Memory) { TaskMem_Free(Memory); }

    CEnum(IDispatch **Items, ULONG Count, ULONG At) : m_Ref(1), m_Items(Items), m_Count(Count), m_At(At)
    {
        InterlockedIncrement(&g_Objects);
    }
    virtual ~CEnum()
    {
        while (m_Count)
            m_Items[--m_Count]->Release();
        TaskMem_Free(m_Items);
        InterlockedDecrement(&g_Objects);
    }
    STDMETHOD(QueryInterface)(REFIID riid, void **Out)
    {
        if (!Out)
            return E_POINTER;
        *Out = NULL;
        if (!IsEqualIID(riid, IID_IUnknown) && !IsEqualIID(riid, IID_IEnumVARIANT))
            return E_NOINTERFACE;
        *Out = static_cast<IEnumVARIANT *>(this);
        AddRef();
        return S_OK;
    }
    STDMETHOD_(ULONG, AddRef)() { return InterlockedIncrement(&m_Ref); }
    STDMETHOD_(ULONG, Release)()
    {
        LONG Ref = InterlockedDecrement(&m_Ref);

        if (!Ref)
            delete this;
        return Ref;
    }
    STDMETHOD(Next)(ULONG Count, VARIANT *Out, ULONG *Done)
    {
        ULONG i;

        if (!Out || (!Done && Count > 1))
            return E_POINTER;
        for (i = 0; i < Count && m_At < m_Count; ++i, ++m_At)
        {
            V_VT(&Out[i]) = VT_DISPATCH;
            V_DISPATCH(&Out[i]) = m_Items[m_At];
            m_Items[m_At]->AddRef();
        }
        if (Done)
            *Done = i;
        return i == Count ? S_OK : S_FALSE;
    }
    STDMETHOD(Skip)(ULONG Count)
    {
        if (Count > m_Count - m_At)
        {
            m_At = m_Count;
            return S_FALSE;
        }
        m_At += Count;
        return S_OK;
    }
    STDMETHOD(Reset)()
    {
        m_At = 0;
        return S_OK;
    }
    STDMETHOD(Clone)(IEnumVARIANT **Out)
    {
        IDispatch **Items;
        ULONG i;

        if (!Out)
            return E_POINTER;
        *Out = NULL;
        Items = (IDispatch **)TaskMem_Alloc((m_Count + 1) * sizeof(*Items));
        if (!Items)
            return E_OUTOFMEMORY;
        for (i = 0; i < m_Count; ++i)
        {
            Items[i] = m_Items[i];
            Items[i]->AddRef();
        }
        *Out = new CEnum(Items, m_Count, m_At);
        return *Out ? S_OK : E_OUTOFMEMORY;
    }

private:
    LONG m_Ref;
    IDispatch **m_Items;
    ULONG m_Count, m_At;
};

HRESULT
CreateEnum(IDispatch **Items, ULONG Count, IUnknown **Out)
{
    *Out = new CEnum(Items, Count, 0);
    return *Out ? S_OK : E_OUTOFMEMORY;
}

/* The DLL ********************************************************************/

class CFactory : public IClassFactory
{
public:
    STDMETHOD(QueryInterface)(REFIID riid, void **Out)
    {
        if (!Out)
            return E_POINTER;
        *Out = NULL;
        if (!IsEqualIID(riid, IID_IUnknown) && !IsEqualIID(riid, IID_IClassFactory))
            return E_NOINTERFACE;
        *Out = static_cast<IClassFactory *>(this);
        return S_OK;
    }
    /* There is only one, and it stays */
    STDMETHOD_(ULONG, AddRef)() { return 2; }
    STDMETHOD_(ULONG, Release)() { return 1; }
    STDMETHOD(CreateInstance)(IUnknown *Outer, REFIID riid, void **Out)
    {
        if (!Out)
            return E_POINTER;
        *Out = NULL;
        return Outer ? CLASS_E_NOAGGREGATION : CreateService(riid, Out);
    }
    STDMETHOD(LockServer)(BOOL Lock)
    {
        if (Lock)
            InterlockedIncrement(&g_Objects);
        else
            InterlockedDecrement(&g_Objects);
        return S_OK;
    }
};

static CFactory g_Factory;

STDAPI
DllGetClassObject(REFCLSID rclsid, REFIID riid, LPVOID *Out)
{
    if (!Out)
        return E_POINTER;
    *Out = NULL;
    if (!IsEqualCLSID(rclsid, CLSID_TaskScheduler))
        return CLASS_E_CLASSNOTAVAILABLE;
    return g_Factory.QueryInterface(riid, Out);
}

STDAPI
DllCanUnloadNow(void)
{
    return g_Objects ? S_FALSE : S_OK;
}

#define CLASS_KEY L"CLSID\\{0f87369f-a4e5-4cfc-bd3e-73e6154572dd}"

static const struct
{
    PCWSTR Key, Name, Value;    /* no Value: the path of this file */
} g_Keys[] =
{
    { CLASS_KEY, NULL, L"TaskScheduler class" },
    { CLASS_KEY L"\\InprocServer32", NULL, NULL },
    { CLASS_KEY L"\\InprocServer32", L"ThreadingModel", L"Both" },
    { CLASS_KEY L"\\ProgID", NULL, L"Schedule.Service.1" },
    { CLASS_KEY L"\\VersionIndependentProgID", NULL, L"Schedule.Service" },
    { CLASS_KEY L"\\TypeLib", NULL, L"{e34cb9f1-c7f7-424c-be29-027dcc09363a}" },
    { L"Schedule.Service.1", NULL, L"TaskScheduler class" },
    { L"Schedule.Service.1\\CLSID", NULL, L"{0f87369f-a4e5-4cfc-bd3e-73e6154572dd}" },
    { L"Schedule.Service", NULL, L"TaskScheduler class" },
    { L"Schedule.Service\\CLSID", NULL, L"{0f87369f-a4e5-4cfc-bd3e-73e6154572dd}" },
    { L"Schedule.Service\\CurVer", NULL, L"Schedule.Service.1" },
};

STDAPI
DllRegisterServer(void)
{
    WCHAR Path[MAX_PATH];
    ITypeLib *Lib;
    PCWSTR Value;
    HKEY Key;
    LONG Error;
    ULONG i;
    HRESULT hr;

    if (!GetModuleFileNameW(g_hInstance, Path, _countof(Path)))
        return HRESULT_FROM_WIN32(GetLastError());
    for (i = 0; i < _countof(g_Keys); ++i)
    {
        Error = RegCreateKeyExW(HKEY_CLASSES_ROOT, g_Keys[i].Key, 0, NULL, 0, KEY_SET_VALUE, NULL, &Key, NULL);
        if (Error)
            return HRESULT_FROM_WIN32(Error);
        Value = g_Keys[i].Value ? g_Keys[i].Value : Path;
        Error = RegSetValueExW(Key, g_Keys[i].Name, 0, REG_SZ, (const BYTE *)Value,
                               (DWORD)(wcslen(Value) + 1) * sizeof(WCHAR));
        RegCloseKey(Key);
        if (Error)
            return HRESULT_FROM_WIN32(Error);
    }
    hr = LoadTypeLibEx(Path, REGKIND_REGISTER, &Lib);
    if (SUCCEEDED(hr))
        Lib->Release();
    return hr;
}

STDAPI
DllUnregisterServer(void)
{
    static const PCWSTR Keys[] = { CLASS_KEY, L"Schedule.Service.1", L"Schedule.Service" };
    ULONG i;

    for (i = 0; i < _countof(Keys); ++i)
        RegDeleteTreeW(HKEY_CLASSES_ROOT, Keys[i]);
    UnRegisterTypeLib(LIBID_TaskScheduler, 1, 0, LOCALE_NEUTRAL, sizeof(void *) == 8 ? SYS_WIN64 : SYS_WIN32);
    return S_OK;
}

extern "C" BOOL WINAPI
DllMain(HINSTANCE hInstance, DWORD Reason, LPVOID Reserved)
{
    if (Reason == DLL_PROCESS_ATTACH)
    {
        g_hInstance = hInstance;
        DisableThreadLibraryCalls(hInstance);
    }
    else if (Reason == DLL_PROCESS_DETACH && !Reserved && g_TypeLib)
    {
        g_TypeLib->Release();
    }
    return TRUE;
}
