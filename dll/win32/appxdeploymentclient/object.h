/*
 * PROJECT:     PawOS app packages
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     What every Windows Runtime object here has in common
 */
#pragma once

#include <winstring.h>
#include <inspectable.h>
#include "winrt_appx.h"

/* Goes into the public part of a class. Its Find(iid) says which table belongs to an interface. */
#define RUNTIME_OBJECT(CLASSNAME) \
    STDMETHOD(QueryInterface)(REFIID iid, void **Out) \
    { \
        if (!Out) return E_POINTER; \
        *Out = Find(iid); \
        if (!*Out) { TRACE(CLASSNAME ": no interface %s\n", debugstr_guid(&iid)); return E_NOINTERFACE; } \
        AddRef(); \
        return S_OK; \
    } \
    STDMETHOD_(ULONG, AddRef)() { return InterlockedIncrement(&Ref); } \
    STDMETHOD_(ULONG, Release)() { LONG Left = InterlockedDecrement(&Ref); if (!Left) delete this; return Left; } \
    STDMETHOD(GetIids)(ULONG *Count, IID **Iids) { *Count = 0; *Iids = NULL; return S_OK; } \
    STDMETHOD(GetRuntimeClassName)(HSTRING *Name) { return WindowsCreateString(L"" CLASSNAME, _countof(CLASSNAME) - 1, Name); } \
    STDMETHOD(GetTrustLevel)(TrustLevel *Level) { *Level = BaseTrust; return S_OK; }

static const GUID FactoryId = { 0x00000035, 0x0000, 0x0000, { 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };

/* Every object can be used from any thread */
static inline BOOL IsBasic(REFIID iid)
{
    static const GUID Agile = { 0x94ea2b94, 0xe9cc, 0x49e0, { 0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90 } };
    static const GUID Inspectable = { 0xaf86e2e0, 0xb12d, 0x4c6a, { 0x9c, 0x5a, 0xd7, 0xaa, 0x65, 0x10, 0x1e, 0x90 } };
    return IsEqualGUID(iid, IID_IUnknown) || IsEqualGUID(iid, Inspectable) || IsEqualGUID(iid, Agile);
}

static inline CStringW FromH(void *Text)
{
    return WindowsGetStringRawBuffer((HSTRING)Text, NULL);
}

static inline HRESULT ToH(const CStringW &Text, void **Out)
{
    return Out ? WindowsCreateString(Text, Text.GetLength(), (HSTRING *)Out) : E_POINTER;
}
