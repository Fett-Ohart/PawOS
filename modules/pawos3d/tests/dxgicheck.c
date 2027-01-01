/*
 * PROJECT:     PawOS 3D
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Does the system's own dxgi.dll list the graphics cards, also without a 3D driver?
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * x86_64-w64-mingw32-gcc -O2 -s -static dxgicheck.c -o dxgicheck.exe -lgdi32 -ldxguid
 */
#define COBJMACROS
#define _WIN32_WINNT 0x0A00
#include <initguid.h>
#include <windows.h>
#include <dxgi1_6.h>
#include <stdio.h>

typedef struct { LUID luid; UINT adapter; } from_luid;
typedef struct { WCHAR name[32]; UINT adapter; LUID luid; UINT source; } from_name;
typedef struct { union { UINT adapter; void *p; }; UINT flags; UINT device; void *buffers[3]; UINT sizes[3]; } create;

int main(void)
{
    static const WCHAR dll[] = L"\\dxgi.dll";
    WCHAR path[MAX_PATH];
    HMODULE gdi = LoadLibraryA("gdi32.dll"), d;
    LONG (WINAPI *open_name)(from_name *) = (void *)GetProcAddress(gdi, "D3DKMTOpenAdapterFromGdiDisplayName");
    LONG (WINAPI *open_luid)(from_luid *) = (void *)GetProcAddress(gdi, "D3DKMTOpenAdapterFromLuid");
    LONG (WINAPI *make)(create *) = (void *)GetProcAddress(gdi, "D3DKMTCreateDevice");
    HRESULT (WINAPI *factory)(REFIID, void **);
    DISPLAY_DEVICEW dd = { sizeof(dd) };
    IDXGIFactory1 *f = NULL;
    IDXGIAdapter1 *a;
    from_name n = { 0 };
    from_luid l = { { 0 } };
    create c = { { 0 } };
    LONG s;
    HRESULT hr;
    UINT i;

    if (open_name && open_luid && make)
    {
        for (i = 0; EnumDisplayDevicesW(NULL, i, &dd, 0); i++)
        {
            wprintf(L"screen %u: %ls, %ls, flags %lx\n", i, dd.DeviceName, dd.DeviceString, dd.StateFlags);
            if (!(dd.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP)) continue;
            lstrcpyW(n.name, dd.DeviceName);
            s = open_name(&n);
            printf("  by name: status %lx, handle %x, luid %lx:%lx, source %u\n", s, n.adapter, n.luid.HighPart, n.luid.LowPart, n.source);
            l.luid = n.luid;
            s = open_luid(&l);
            printf("  by luid: status %lx, handle %x\n", s, l.adapter);
            memset(&c, 0, sizeof(c));
            c.adapter = l.adapter;
            s = make(&c);
            printf("  device: status %lx, handle %x\n", s, c.device);
        }
    }

    GetSystemDirectoryW(path, MAX_PATH - 10);
    lstrcatW(path, dll);
    d = LoadLibraryW(path);
    factory = d ? (void *)GetProcAddress(d, "CreateDXGIFactory1") : NULL;
    if (!factory) { printf("dxgicheck: no dxgi, error %lu\n", GetLastError()); return 1; }
    hr = factory(&IID_IDXGIFactory1, (void **)&f);
    printf("CreateDXGIFactory1: %lx\n", hr);
    if (FAILED(hr)) { printf("dxgicheck: WRONG\n"); return 1; }
    for (i = 0; IDXGIFactory1_EnumAdapters1(f, i, &a) == S_OK; i++)
    {
        DXGI_ADAPTER_DESC1 desc;
        IDXGIAdapter1_GetDesc1(a, &desc);
        wprintf(L"card %u: %ls, maker %04x, card %04x, %Iu MB, flags %x\n", i, desc.Description, desc.VendorId, desc.DeviceId, desc.DedicatedVideoMemory >> 20, desc.Flags);
        IDXGIAdapter1_Release(a);
    }
    IDXGIFactory1_Release(f);
    printf("dxgicheck: right, %u card(s)\n", i);
    return 0;
}
