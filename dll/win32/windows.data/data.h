/*
 * PROJECT:     PawOS Windows.Data
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     What the XML and the JSON part share
 * COPYRIGHT:   Copyright 2027 Rune Paw Games
 */

#pragma once

#include <stdarg.h>
#include <stdlib.h>
#include <wchar.h>

#define COBJMACROS
#include <windef.h>
#include <winbase.h>
#include <objbase.h>
#include <oleauto.h>
#include <winstring.h>
#include <activation.h>
#include <msxml2.h>
#include <wine/debug.h>

WINE_DEFAULT_DEBUG_CHANNEL(msxml);

#define CALL virtual HRESULT STDMETHODCALLTYPE
#define NUMBER(Name, a, b, c, ...) static const GUID Name = { a, b, c, { __VA_ARGS__ } }

/* How many objects programs hold */
extern LONG Objects;

HRESULT JsonFactory(PCWSTR Name, IActivationFactory **Out);

struct Object
{
    LONG References = 1;

    Object() { InterlockedIncrement(&Objects); }
    virtual ~Object() { InterlockedDecrement(&Objects); }

    /* No memory gives NULL, no exception */
    static void *operator new(size_t Size) noexcept { return malloc(Size); }
    static void operator delete(void *Memory) { free(Memory); }
};

/* What every WinRT object answers. Find() says which interfaces the class has. */
#define INSPECTABLE(Name) \
    INSPECTABLE_QUERY \
    INSPECTABLE_REST(Name)

#define INSPECTABLE_QUERY \
    STDMETHODIMP QueryInterface(REFIID Id, void **Out) override \
    { \
        if (!Out) \
            return E_POINTER; \
        *Out = Find(Id); \
        if (!*Out) \
        { \
            TRACE("%s not here\n", debugstr_guid(&Id)); \
            return E_NOINTERFACE; \
        } \
        InterlockedIncrement(&References); \
        return S_OK; \
    }

#define INSPECTABLE_REST(Name) \
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&References); } \
    STDMETHODIMP_(ULONG) Release() override \
    { \
        ULONG Left = InterlockedDecrement(&References); \
        if (!Left) \
            delete this; \
        return Left; \
    } \
    STDMETHODIMP GetIids(ULONG *Count, IID **Ids) override \
    { \
        *Count = 0; \
        *Ids = NULL; \
        return S_OK; \
    } \
    STDMETHODIMP GetRuntimeClassName(HSTRING *Class) override { return MakeString(Name, Class); } \
    STDMETHODIMP GetTrustLevel(TrustLevel *Level) override \
    { \
        *Level = BaseTrust; \
        return S_OK; \
    }

static inline BOOL Is(REFIID Id, REFIID Other)
{
    return IsEqualGUID(Id, Other);
}

static inline BOOL IsBasic(REFIID Id)
{
    return Is(Id, IID_IUnknown) || Is(Id, IID_IInspectable) || Is(Id, IID_IAgileObject);
}

static inline HRESULT MakeString(PCWSTR Text, HSTRING *Out)
{
    return WindowsCreateString(Text, Text ? wcslen(Text) : 0, Out);
}

template<class T> struct Ptr
{
    T *p = NULL;

    Ptr() {}
    Ptr(const Ptr &) = delete;
    ~Ptr()
    {
        if (p)
            p->Release();
    }
    T **operator&() { return &p; }
    T *operator->() const { return p; }
    operator T *() const { return p; }
};
