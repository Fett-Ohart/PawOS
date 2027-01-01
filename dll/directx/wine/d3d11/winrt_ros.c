/*
 * PROJECT:     ReactOS Direct3D 11
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Windows Runtime objects around DXGI devices and surfaces
 *              (CreateDirect3D11DeviceFromDXGIDevice and
 *              CreateDirect3D11SurfaceFromDXGISurface), as programs that
 *              capture the screen use them
 */

#define COBJMACROS
#include "d3d11_private.h"
#include <inspectable.h>

WINE_DEFAULT_DEBUG_CHANNEL(d3d11);

static const GUID IID_IDirect3DDevice_rt = {0xa37624ab,0x8d5f,0x4650,{0x9d,0x3e,0x9e,0xae,0x3d,0x9b,0xc6,0x70}};
static const GUID IID_IDirect3DSurface_rt = {0x0bf4a146,0x13c1,0x4694,{0xbe,0xe3,0x7a,0xbf,0x15,0xea,0xf5,0x86}};
static const GUID IID_IClosable_rt = {0x30d5a829,0x7fa4,0x4026,{0x83,0xbb,0xd7,0x5b,0xae,0x4e,0xa9,0x9e}};
static const GUID IID_IDirect3DDxgiInterfaceAccess_rt = {0xa9b3d012,0x3df2,0x4ee3,{0xb8,0xd1,0x86,0x95,0xf4,0x57,0xd3,0xc1}};
static const GUID IID_IInspectable_rt = {0xaf86e2e0,0xb12d,0x4c6a,{0x9c,0x5a,0xd7,0xaa,0x65,0x10,0x1e,0x90}};

#define RO_E_CLOSED_RT ((HRESULT)0x80000013)

struct surface_description
{
    INT32 width;
    INT32 height;
    INT32 format;
    INT32 multisample_count;
    INT32 multisample_quality;
};

struct rt_object;

/* IDirect3DDevice, IDirect3DSurface and IClosable all are an IInspectable with
 * one more method; only the arguments of that method differ. */
struct rt_vtbl
{
    HRESULT (WINAPI *QueryInterface)(void **iface, REFIID iid, void **out);
    ULONG (WINAPI *AddRef)(void **iface);
    ULONG (WINAPI *Release)(void **iface);
    HRESULT (WINAPI *GetIids)(void **iface, ULONG *count, IID **iids);
    HRESULT (WINAPI *GetRuntimeClassName)(void **iface, HSTRING *name);
    HRESULT (WINAPI *GetTrustLevel)(void **iface, TrustLevel *level);
    void *method;
};

struct access_vtbl
{
    HRESULT (WINAPI *QueryInterface)(void **iface, REFIID iid, void **out);
    ULONG (WINAPI *AddRef)(void **iface);
    ULONG (WINAPI *Release)(void **iface);
    HRESULT (WINAPI *GetInterface)(void **iface, REFIID iid, void **out);
};

enum { FACE_MAIN, FACE_CLOSABLE, FACE_ACCESS, FACE_COUNT };

struct rt_face
{
    const void *vtbl;
    struct rt_object *object;
};

struct rt_object
{
    struct rt_face faces[FACE_COUNT];
    LONG refcount;
    BOOL is_surface;
    BOOL closed;
    IUnknown *inner;
};

static struct rt_object *object_from_iface(void **iface)
{
    return ((struct rt_face *)iface)->object;
}

static HRESULT WINAPI rt_QueryInterface(void **iface, REFIID iid, void **out)
{
    struct rt_object *object = object_from_iface(iface);
    unsigned int face;

    if (!out)
        return E_POINTER;

    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable_rt)
            || IsEqualGUID(iid, &IID_IAgileObject)
            || IsEqualGUID(iid, object->is_surface ? &IID_IDirect3DSurface_rt : &IID_IDirect3DDevice_rt))
        face = FACE_MAIN;
    else if (IsEqualGUID(iid, &IID_IClosable_rt))
        face = FACE_CLOSABLE;
    else if (IsEqualGUID(iid, &IID_IDirect3DDxgiInterfaceAccess_rt))
        face = FACE_ACCESS;
    else
    {
        WARN("%s not implemented.\n", debugstr_guid(iid));
        *out = NULL;
        return E_NOINTERFACE;
    }

    InterlockedIncrement(&object->refcount);
    *out = &object->faces[face];
    return S_OK;
}

static ULONG WINAPI rt_AddRef(void **iface)
{
    return InterlockedIncrement(&object_from_iface(iface)->refcount);
}

static ULONG WINAPI rt_Release(void **iface)
{
    struct rt_object *object = object_from_iface(iface);
    ULONG refcount = InterlockedDecrement(&object->refcount);

    if (!refcount)
    {
        IUnknown_Release(object->inner);
        HeapFree(GetProcessHeap(), 0, object);
    }
    return refcount;
}

static HRESULT WINAPI rt_GetIids(void **iface, ULONG *count, IID **iids)
{
    struct rt_object *object = object_from_iface(iface);

    if (!count || !iids)
        return E_POINTER;

    *count = 0;
    if (!(*iids = CoTaskMemAlloc(3 * sizeof(**iids))))
        return E_OUTOFMEMORY;
    (*iids)[0] = object->is_surface ? IID_IDirect3DSurface_rt : IID_IDirect3DDevice_rt;
    (*iids)[1] = IID_IClosable_rt;
    (*iids)[2] = IID_IDirect3DDxgiInterfaceAccess_rt;
    *count = 3;
    return S_OK;
}

static HRESULT WINAPI rt_GetRuntimeClassName(void **iface, HSTRING *name)
{
    static const WCHAR device_name[] = L"Windows.Graphics.DirectX.Direct3D11.Direct3DDevice";
    static const WCHAR surface_name[] = L"Windows.Graphics.DirectX.Direct3D11.Direct3DSurface";
    const WCHAR *string = object_from_iface(iface)->is_surface ? surface_name : device_name;
    HRESULT (WINAPI *create_string)(const WCHAR *, UINT32, HSTRING *);
    HMODULE combase;

    if (!name)
        return E_POINTER;
    *name = NULL;

    /* Whoever asks this uses the Windows Runtime, so combase is there already */
    if (!(combase = GetModuleHandleW(L"combase.dll"))
            || !(create_string = (void *)GetProcAddress(combase, "WindowsCreateString")))
        return E_NOTIMPL;
    return create_string(string, lstrlenW(string), name);
}

static HRESULT WINAPI rt_GetTrustLevel(void **iface, TrustLevel *level)
{
    if (!level)
        return E_POINTER;
    *level = BaseTrust;
    return S_OK;
}

static HRESULT WINAPI device_Trim(void **iface)
{
    struct rt_object *object = object_from_iface(iface);
    IDXGIDevice3 *device;

    if (object->closed)
        return RO_E_CLOSED_RT;
    if (SUCCEEDED(IUnknown_QueryInterface(object->inner, &IID_IDXGIDevice3, (void **)&device)))
    {
        IDXGIDevice3_Trim(device);
        IDXGIDevice3_Release(device);
    }
    return S_OK;
}

static HRESULT WINAPI surface_get_Description(void **iface, struct surface_description *out)
{
    struct rt_object *object = object_from_iface(iface);
    DXGI_SURFACE_DESC desc;
    HRESULT hr;

    if (!out)
        return E_POINTER;
    if (object->closed)
        return RO_E_CLOSED_RT;
    if (FAILED(hr = IDXGISurface_GetDesc((IDXGISurface *)object->inner, &desc)))
        return hr;

    /* DirectXPixelFormat has the same numbers as DXGI_FORMAT */
    out->width = desc.Width;
    out->height = desc.Height;
    out->format = desc.Format;
    out->multisample_count = desc.SampleDesc.Count;
    out->multisample_quality = desc.SampleDesc.Quality;
    return S_OK;
}

static HRESULT WINAPI rt_Close(void **iface)
{
    object_from_iface(iface)->closed = TRUE;
    return S_OK;
}

static HRESULT WINAPI access_GetInterface(void **iface, REFIID iid, void **out)
{
    struct rt_object *object = object_from_iface(iface);

    if (!out)
        return E_POINTER;
    *out = NULL;
    if (object->closed)
        return RO_E_CLOSED_RT;
    return IUnknown_QueryInterface(object->inner, iid, out);
}

#define RT_METHODS rt_QueryInterface, rt_AddRef, rt_Release, rt_GetIids, rt_GetRuntimeClassName, rt_GetTrustLevel

static const struct rt_vtbl device_vtbl = { RT_METHODS, device_Trim };
static const struct rt_vtbl surface_vtbl = { RT_METHODS, surface_get_Description };
static const struct rt_vtbl closable_vtbl = { RT_METHODS, rt_Close };
static const struct access_vtbl access_vtbl = { rt_QueryInterface, rt_AddRef, rt_Release, access_GetInterface };

static HRESULT create_rt_object(IUnknown *source, REFIID iid, BOOL is_surface, IInspectable **out)
{
    struct rt_object *object;
    unsigned int i;
    HRESULT hr;

    if (!out)
        return E_POINTER;
    *out = NULL;
    if (!source)
        return E_INVALIDARG;

    if (!(object = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*object))))
        return E_OUTOFMEMORY;
    if (FAILED(hr = IUnknown_QueryInterface(source, iid, (void **)&object->inner)))
    {
        HeapFree(GetProcessHeap(), 0, object);
        return hr;
    }

    object->refcount = 1;
    object->is_surface = is_surface;
    object->faces[FACE_MAIN].vtbl = is_surface ? &surface_vtbl : &device_vtbl;
    object->faces[FACE_CLOSABLE].vtbl = &closable_vtbl;
    object->faces[FACE_ACCESS].vtbl = &access_vtbl;
    for (i = 0; i < FACE_COUNT; ++i)
        object->faces[i].object = object;

    *out = (IInspectable *)&object->faces[FACE_MAIN];
    return S_OK;
}

HRESULT WINAPI CreateDirect3D11DeviceFromDXGIDevice(IDXGIDevice *dxgi_device, IInspectable **graphics_device)
{
    TRACE("dxgi_device %p, graphics_device %p.\n", dxgi_device, graphics_device);

    return create_rt_object((IUnknown *)dxgi_device, &IID_IDXGIDevice, FALSE, graphics_device);
}

HRESULT WINAPI CreateDirect3D11SurfaceFromDXGISurface(IDXGISurface *dxgi_surface, IInspectable **graphics_surface)
{
    TRACE("dxgi_surface %p, graphics_surface %p.\n", dxgi_surface, graphics_surface);

    return create_rt_object((IUnknown *)dxgi_surface, &IID_IDXGISurface, TRUE, graphics_surface);
}
