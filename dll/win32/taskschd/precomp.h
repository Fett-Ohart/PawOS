/*
 * PROJECT:     PawOS Task Scheduler for programs (taskschd.dll)
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the objects share
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Every object is a window onto a piece of the task's XML tree (see pawtasks.h) and keeps nothing of its own, so
 * whatever a program sets is in the XML at once, and whatever it reads comes from there.
 */

#pragma once

#define WIN32_NO_STATUS
#define COBJMACROS
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <objbase.h>
#include <oleauto.h>
#include <olectl.h>
#include <strsafe.h>

/* GCC has no __uuidof. The headers widl makes announce their numbers through this macro. */
template <class I> const IID &IidOf();
#undef __CRT_UUID_DECL
#define __CRT_UUID_DECL(I, l, w1, w2, b1, b2, b3, b4, b5, b6, b7, b8)                       \
    extern "C++" template <> inline const IID &IidOf<I>()                                   \
    {                                                                                       \
        static const IID Id = { l, w1, w2, { b1, b2, b3, b4, b5, b6, b7, b8 } };            \
        return Id;                                                                          \
    }
#include <taskschd.h>

#include <pawtasks.h>
#include <pawtaskc.h>
#include <wine/debug.h>

extern HINSTANCE g_hInstance;
extern LONG g_Objects;

#define E_NOT_CONNECTED HRESULT_FROM_WIN32(ERROR_ONLY_IF_CONNECTED)

/* Asks one of our own objects for its CPart. No reference is added. */
extern const IID IID_PawPart;

HRESULT GetTypeInfoOf(REFIID riid, ITypeInfo **Info, BOOL Outside);

/* One word for each value, for the enumerations that are text in the XML */
struct WORDS
{
    LONG Value;
    PCWSTR Text;
};

class CPart
{
public:
    static void *operator new(size_t Size) throw() { return TaskMem_Alloc(Size); }
    static void operator delete(void *Memory) { TaskMem_Free(Memory); }

    CPart(PTASKNODE Node, PCWSTR Prefix) : m_Ref(1), m_Node(Node ? TaskNode_AddRef(Node) : NULL), m_Prefix(Prefix)
    {
        InterlockedIncrement(&g_Objects);
    }
    virtual ~CPart()
    {
        if (m_Node)
            TaskNode_Release(m_Node);
        InterlockedDecrement(&g_Objects);
    }

    /* The node itself, NULL if there is none yet */
    PTASKNODE Find(PCWSTR Sub = L"") { WCHAR Path[128]; return TaskNode_Find(m_Node, Join(Path, Sub)); }
    PTASKNODE Make(PCWSTR Sub = L"") { WCHAR Path[128]; return TaskNode_Make(m_Node, Join(Path, Sub)); }

    HRESULT GetText(PCWSTR Sub, BSTR *Out, PCWSTR Default = NULL);
    HRESULT PutText(PCWSTR Sub, BSTR In);
    HRESULT GetFlag(PCWSTR Sub, VARIANT_BOOL *Out, BOOL Default);
    HRESULT PutFlag(PCWSTR Sub, VARIANT_BOOL In);
    HRESULT PutNumber(PCWSTR Sub, LONG In, LONG Min, LONG Max);
    HRESULT GetWord(PCWSTR Sub, const WORDS *Words, LONG *Out, LONG Default);
    HRESULT PutWord(PCWSTR Sub, const WORDS *Words, LONG In);
    HRESULT GetAttr(PCWSTR Name, BSTR *Out);
    HRESULT PutAttr(PCWSTR Name, BSTR In);
    HRESULT GetXml(BSTR *Out);
    HRESULT PutXml(BSTR In);

    /* Copies what another object shows into this one */
    HRESULT CopyFrom(IUnknown *Other);
    HRESULT CopyFrom(PTASKNODE Other);

    PTASKNODE Node() { return m_Node; }

protected:
    LONG m_Ref;
    PTASKNODE m_Node;
    PCWSTR m_Prefix;

private:
    PCWSTR Join(WCHAR (&Path)[128], PCWSTR Sub);
};

HRESULT TextOut(PCWSTR Text, BSTR *Out);

template<class I>
class CObject : public I, public CPart
{
public:
    CObject(PTASKNODE Node = NULL, PCWSTR Prefix = L"") : CPart(Node, Prefix) { }

    virtual BOOL Is(REFIID) { return FALSE; }   /* what I inherits from, other than IDispatch */

    STDMETHOD(QueryInterface)(REFIID riid, void **Out)
    {
        if (!Out)
            return E_POINTER;
        *Out = NULL;
        if (IsEqualIID(riid, IID_PawPart))
        {
            *Out = static_cast<CPart *>(this);
            return S_OK;
        }
        if (!IsEqualIID(riid, IID_IUnknown) && !IsEqualIID(riid, IID_IDispatch) && !IsEqualIID(riid, IidOf<I>()) &&
            !Is(riid))
        {
            return E_NOINTERFACE;
        }
        *Out = static_cast<I *>(this);
        AddRef();
        return S_OK;
    }
    STDMETHOD_(ULONG, AddRef)() { return InterlockedIncrement(&m_Ref); }
    STDMETHOD_(ULONG, Release)()
    {
        LONG Ref = InterlockedDecrement(&m_Ref);

        if (!Ref)
            delete static_cast<CPart *>(this);
        return Ref;
    }

    STDMETHOD(GetTypeInfoCount)(UINT *Count)
    {
        if (!Count)
            return E_POINTER;
        *Count = 1;
        return S_OK;
    }
    STDMETHOD(GetTypeInfo)(UINT Index, LCID, ITypeInfo **Info)
    {
        if (!Info)
            return E_POINTER;
        *Info = NULL;
        return Index ? DISP_E_BADINDEX : GetTypeInfoOf(IidOf<I>(), Info, TRUE);
    }
    STDMETHOD(GetIDsOfNames)(REFIID, LPOLESTR *Names, UINT Count, LCID, DISPID *Ids)
    {
        ITypeInfo *Info;
        HRESULT hr = GetTypeInfoOf(IidOf<I>(), &Info, FALSE);

        if (SUCCEEDED(hr))
        {
            hr = Info->GetIDsOfNames(Names, Count, Ids);
            Info->Release();
        }
        return hr;
    }
    STDMETHOD(Invoke)(DISPID Id, REFIID, LCID, WORD Flags, DISPPARAMS *Params, VARIANT *Result, EXCEPINFO *Except,
                      UINT *Wrong)
    {
        ITypeInfo *Info;
        HRESULT hr = GetTypeInfoOf(IidOf<I>(), &Info, FALSE);

        if (SUCCEEDED(hr))
        {
            hr = Info->Invoke(static_cast<I *>(this), Id, Flags, Params, Result, Except, Wrong);
            Info->Release();
        }
        return hr;
    }
};

#define TEXT_PROP(Name, Sub) \
    STDMETHOD(get_##Name)(BSTR *Out) { return GetText(Sub, Out); } \
    STDMETHOD(put_##Name)(BSTR In) { return PutText(Sub, In); }

#define FLAG_PROP(Name, Sub, Default) \
    STDMETHOD(get_##Name)(VARIANT_BOOL *Out) { return GetFlag(Sub, Out, Default); } \
    STDMETHOD(put_##Name)(VARIANT_BOOL In) { return PutFlag(Sub, In); }

#define WORD_PROP(Name, Type, Sub, Words, Default) \
    STDMETHOD(get_##Name)(Type *Out) \
    { \
        LONG Value; \
        HRESULT hr = Out ? GetWord(Sub, Words, &Value, Default) : E_POINTER; \
        if (SUCCEEDED(hr)) \
            *Out = (Type)Value; \
        return hr; \
    } \
    STDMETHOD(put_##Name)(Type In) { return PutWord(Sub, Words, In); }

#define XML_PROP \
    STDMETHOD(get_XmlText)(BSTR *Out) { return GetXml(Out); } \
    STDMETHOD(put_XmlText)(BSTR In) { return PutXml(In); }

/* A piece of the task that is an object of its own */
#define PART_PROP(Name, Interface, Create) \
    STDMETHOD(get_##Name)(Interface **Out) { return Out ? GiveOut(Create, Out) : E_POINTER; } \
    STDMETHOD(put_##Name)(Interface *In) { return Copy(Create, In); }

/* Hands over a new object, and the only reference to it */
template<class C, class I>
HRESULT GiveOut(C *Object, I **Out)
{
    *Out = Object;
    return Object ? S_OK : E_OUTOFMEMORY;
}

template<class C>
HRESULT Copy(C *Target, IUnknown *Source)
{
    HRESULT hr;

    if (!Target)
        return E_OUTOFMEMORY;
    hr = Target->CopyFrom(Source);
    Target->Release();
    return hr;
}

/* For Each. Takes over the references in Items, and Items itself (from TaskMem_Alloc). */
HRESULT CreateEnum(IDispatch **Items, ULONG Count, IUnknown **Out);

HRESULT CreateDefinition(PTASKNODE Root, ITaskDefinition **Out);
HRESULT CreateTriggers(PTASKNODE Root, ITriggerCollection **Out);
HRESULT CreateActions(PTASKNODE Root, IActionCollection **Out);
HRESULT CreateService(REFIID riid, void **Out);

/* 1 for the first, also as text and by reference */
HRESULT IndexFrom(const VARIANT *Index, LONG *Out);

/* The two collections that live in the XML: triggers and actions */
template<class ICollection, class IItem>
class CNodes : public CObject<ICollection>
{
public:
    CNodes(PTASKNODE Root, PCWSTR Prefix) : CObject<ICollection>(Root, Prefix) { }

    virtual HRESULT Wrap(PTASKNODE Node, IItem **Out) = 0;

    PTASKNODE At(LONG Index)
    {
        PTASKNODE Node = this->Find();

        for (Node = Node ? Node->Child : NULL; Node && --Index > 0; Node = Node->Next);
        return Node;
    }
    STDMETHOD(get_Count)(LONG *Out)
    {
        PTASKNODE Node;

        if (!Out)
            return E_POINTER;
        *Out = 0;
        for (Node = At(1); Node; Node = Node->Next)
            ++*Out;
        return S_OK;
    }
    STDMETHOD(get_Item)(LONG Index, IItem **Out)
    {
        PTASKNODE Node;

        if (!Out)
            return E_POINTER;
        *Out = NULL;
        Node = Index > 0 ? At(Index) : NULL;
        return Node ? Wrap(Node, Out) : E_INVALIDARG;
    }
    STDMETHOD(get__NewEnum)(IUnknown **Out)
    {
        IDispatch **Items;
        IItem *Item;
        PTASKNODE Node;
        LONG Count, i = 0;

        if (!Out)
            return E_POINTER;
        *Out = NULL;
        get_Count(&Count);
        Items = (IDispatch **)TaskMem_Alloc((Count + 1) * sizeof(*Items));
        if (!Items)
            return E_OUTOFMEMORY;
        for (Node = At(1); Node && i < Count; Node = Node->Next)
        {
            if (SUCCEEDED(Wrap(Node, &Item)))
                Items[i++] = Item;
        }
        return CreateEnum(Items, i, Out);
    }
    STDMETHOD(Remove)(VARIANT Index)
    {
        PTASKNODE Node;
        LONG Number;
        HRESULT hr = IndexFrom(&Index, &Number);

        if (FAILED(hr))
            return hr;
        Node = Number > 0 ? At(Number) : NULL;
        if (!Node)
            return E_INVALIDARG;
        TaskNode_Remove(Node);
        return S_OK;
    }
    STDMETHOD(Clear)()
    {
        PTASKNODE Node = this->Find();

        if (Node)
            TaskNode_Clear(Node);
        return S_OK;
    }
};
