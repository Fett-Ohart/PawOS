/*
 * PROJECT:     PawOS WMI
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Unsecured apartment: programs that want news from WMI get a stand-in for their receiver here
 * COPYRIGHT:   Copyright 2027 Rune Paw Games
 *
 * In Windows, WMI is a service and can't always call back into a program, so the program hands
 * this helper its receiver and gives WMI the helper's. In PawOS, WMI runs inside the program that
 * asks. The receiver can therefore go back as it came: COM turns it into the program's own object
 * again on the way home, and nothing has to travel through this helper.
 */

#include <stdarg.h>

#define COBJMACROS
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <objbase.h>
#include <initguid.h>
#include <wbemcli.h>

static DWORD MainThread;

/* How many objects and locks programs hold. The last one gone ends the helper. */
static void Leave(void)
{
    if (!CoReleaseServerProcess())
        PostThreadMessageW(MainThread, WM_QUIT, 0, 0);
}

/* THE APARTMENT *************************************************************/

typedef struct
{
    IUnsecuredApartment IUnsecuredApartment_iface;
    LONG References;
} APARTMENT;

static HRESULT WINAPI
Apartment_QueryInterface(IUnsecuredApartment *This, REFIID Id, void **Out)
{
    if (IsEqualGUID(Id, &IID_IUnknown) || IsEqualGUID(Id, &IID_IUnsecuredApartment))
    {
        *Out = This;
        IUnsecuredApartment_AddRef(This);
        return S_OK;
    }
    *Out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI
Apartment_AddRef(IUnsecuredApartment *This)
{
    return InterlockedIncrement(&((APARTMENT *)This)->References);
}

static ULONG WINAPI
Apartment_Release(IUnsecuredApartment *This)
{
    ULONG Left = InterlockedDecrement(&((APARTMENT *)This)->References);

    if (!Left)
    {
        HeapFree(GetProcessHeap(), 0, This);
        Leave();
    }
    return Left;
}

static HRESULT WINAPI
Apartment_CreateObjectStub(IUnsecuredApartment *This, IUnknown *Object, IUnknown **Stub)
{
    if (!Stub)
        return E_POINTER;
    *Stub = Object;
    if (!Object)
        return E_INVALIDARG;
    IUnknown_AddRef(Object);
    return S_OK;
}

static IUnsecuredApartmentVtbl ApartmentVtbl =
{
    Apartment_QueryInterface,
    Apartment_AddRef,
    Apartment_Release,
    Apartment_CreateObjectStub
};

/* THE CLASS *****************************************************************/

static HRESULT WINAPI
Factory_QueryInterface(IClassFactory *This, REFIID Id, void **Out)
{
    if (IsEqualGUID(Id, &IID_IUnknown) || IsEqualGUID(Id, &IID_IClassFactory))
    {
        *Out = This;
        return S_OK;
    }
    *Out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI
Factory_AddRef(IClassFactory *This)
{
    return 2;
}

static ULONG WINAPI
Factory_Release(IClassFactory *This)
{
    return 1;
}

static HRESULT WINAPI
Factory_CreateInstance(IClassFactory *This, IUnknown *Outer, REFIID Id, void **Out)
{
    APARTMENT *New;
    HRESULT hr;

    *Out = NULL;
    if (Outer)
        return CLASS_E_NOAGGREGATION;
    New = HeapAlloc(GetProcessHeap(), 0, sizeof(*New));
    if (!New)
        return E_OUTOFMEMORY;
    New->IUnsecuredApartment_iface.lpVtbl = &ApartmentVtbl;
    New->References = 1;
    CoAddRefServerProcess();
    hr = IUnsecuredApartment_QueryInterface(&New->IUnsecuredApartment_iface, Id, Out);
    IUnsecuredApartment_Release(&New->IUnsecuredApartment_iface);
    return hr;
}

static HRESULT WINAPI
Factory_LockServer(IClassFactory *This, BOOL Lock)
{
    if (Lock)
        CoAddRefServerProcess();
    else
        Leave();
    return S_OK;
}

static IClassFactoryVtbl FactoryVtbl =
{
    Factory_QueryInterface,
    Factory_AddRef,
    Factory_Release,
    Factory_CreateInstance,
    Factory_LockServer
};
static IClassFactory Factory = { &FactoryVtbl };

int WINAPI
wWinMain(HINSTANCE Instance, HINSTANCE Previous, LPWSTR CommandLine, int Show)
{
    DWORD Cookie;
    UINT_PTR Timer;
    BOOL Used = FALSE;
    MSG Message;

    /* Only COM has a use for this program */
    if (!wcsstr(CommandLine, L"mbedding"))
        return 0;

    MainThread = GetCurrentThreadId();
    PeekMessageW(&Message, NULL, WM_USER, WM_USER, PM_NOREMOVE);
    if (FAILED(CoInitializeEx(NULL, COINIT_MULTITHREADED)))
        return 1;
    if (SUCCEEDED(CoRegisterClassObject(&CLSID_UnsecuredApartment, (IUnknown *)&Factory,
                                        CLSCTX_LOCAL_SERVER, REGCLS_MULTIPLEUSE, &Cookie)))
    {
        /* Nobody came within a minute, for example because the program ended: go too */
        Timer = SetTimer(NULL, 0, 60000, NULL);
        while (GetMessageW(&Message, NULL, 0, 0) > 0)
        {
            if (Message.message == WM_TIMER && Message.wParam == Timer && !Used)
            {
                CoAddRefServerProcess();
                if (!CoReleaseServerProcess())
                    break;
                KillTimer(NULL, Timer);
                Used = TRUE;
            }
            DispatchMessageW(&Message);
        }
        CoRevokeClassObject(Cookie);
    }
    CoUninitialize();
    return 0;
}
