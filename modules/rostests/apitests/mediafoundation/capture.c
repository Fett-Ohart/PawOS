/*
 * PROJECT:     PawOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for MFCreateDeviceSourceActivate
 */

#define COBJMACROS

#include <stdarg.h>
#include "windef.h"
#include "winbase.h"
#include "initguid.h"
#include "mfapi.h"
#include "mfidl.h"
#include "mferror.h"

#include "wine/test.h"

static void test_arguments(void)
{
    IMFAttributes *attributes;
    IMFActivate *activate;
    HRESULT hr;

    hr = MFCreateAttributes(&attributes, 2);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);

    hr = MFCreateDeviceSourceActivate(NULL, &activate);
    ok(FAILED(hr), "Unexpected hr %#lx.\n", hr);
    hr = MFCreateDeviceSourceActivate(attributes, NULL);
    ok(FAILED(hr), "Unexpected hr %#lx.\n", hr);

    /* The kind of device is required */
    activate = (void *)0xdeadbeef;
    hr = MFCreateDeviceSourceActivate(attributes, &activate);
    ok(hr == MF_E_ATTRIBUTENOTFOUND, "Unexpected hr %#lx.\n", hr);
    ok(!activate, "Unexpected pointer %p.\n", activate);

    hr = IMFAttributes_SetGUID(attributes, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, &IID_IUnknown);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    hr = MFCreateDeviceSourceActivate(attributes, &activate);
    ok(FAILED(hr), "Unexpected hr %#lx.\n", hr);

    /* So is the camera */
    hr = IMFAttributes_SetGUID(attributes, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    hr = MFCreateDeviceSourceActivate(attributes, &activate);
    ok(FAILED(hr), "Unexpected hr %#lx.\n", hr);

    /* But not the microphone */
    hr = IMFAttributes_SetGUID(attributes, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_AUDCAP_GUID);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    hr = MFCreateDeviceSourceActivate(attributes, &activate);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr)) IMFActivate_Release(activate);

    IMFAttributes_Release(attributes);
}

static void test_missing_camera(void)
{
    static const WCHAR link[] = L"\\\\?\\usb#vid_0000&pid_0000#no such camera";
    IMFAttributes *attributes;
    IMFMediaSource *source;
    IMFActivate *activate;
    WCHAR buffer[64];
    UINT32 length;
    HRESULT hr;
    GUID guid;

    hr = MFCreateAttributes(&attributes, 2);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    IMFAttributes_SetGUID(attributes, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    IMFAttributes_SetString(attributes, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, link);

    hr = MFCreateDeviceSourceActivate(attributes, &activate);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    if (FAILED(hr))
    {
        IMFAttributes_Release(attributes);
        return;
    }

    /* The object has a copy of its own */
    IMFAttributes_DeleteAllItems(attributes);
    IMFAttributes_Release(attributes);

    hr = IMFActivate_GetGUID(activate, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, &guid);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    ok(IsEqualGUID(&guid, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID), "Unexpected guid %s.\n", debugstr_guid(&guid));
    hr = IMFActivate_GetString(activate, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, buffer,
            ARRAY_SIZE(buffer), &length);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    ok(!wcscmp(buffer, link), "Unexpected link %s.\n", debugstr_w(buffer));

    source = (void *)0xdeadbeef;
    hr = IMFActivate_ActivateObject(activate, &IID_IMFMediaSource, (void **)&source);
    ok(FAILED(hr), "Unexpected hr %#lx.\n", hr);
    hr = IMFActivate_ShutdownObject(activate);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    ok(!IMFActivate_Release(activate), "Object is still in use.\n");
}

static void test_real_cameras(void)
{
    IMFActivate **devices, *activate;
    IMFPresentationDescriptor *pd;
    IMFAttributes *attributes;
    IMFMediaSource *source;
    UINT32 count = 0, i;
    WCHAR *link;
    HRESULT hr;

    hr = MFCreateAttributes(&attributes, 2);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    IMFAttributes_SetGUID(attributes, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    hr = MFEnumDeviceSources(attributes, &devices, &count);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    if (FAILED(hr) || !count)
    {
        skip("No camera, so none was opened.\n");
        IMFAttributes_Release(attributes);
        return;
    }

    for (i = 0; i < count; ++i)
    {
        hr = IMFActivate_GetAllocatedString(devices[i], &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, &link, NULL);
        ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
        trace("Camera %s.\n", debugstr_w(link));
        IMFAttributes_SetString(attributes, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, link);
        CoTaskMemFree(link);

        hr = MFCreateDeviceSourceActivate(attributes, &activate);
        ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
        hr = IMFActivate_ActivateObject(activate, &IID_IMFMediaSource, (void **)&source);
        ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
        if (SUCCEEDED(hr))
        {
            hr = IMFMediaSource_CreatePresentationDescriptor(source, &pd);
            ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
            if (SUCCEEDED(hr)) IMFPresentationDescriptor_Release(pd);
            IMFMediaSource_Release(source);
        }
        hr = IMFActivate_ShutdownObject(activate);
        ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
        IMFActivate_Release(activate);
        IMFActivate_Release(devices[i]);
    }
    CoTaskMemFree(devices);
    IMFAttributes_Release(attributes);
}

START_TEST(capture)
{
    HRESULT hr;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    hr = MFStartup(MF_VERSION, MFSTARTUP_FULL);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);

    test_arguments();
    test_missing_camera();
    test_real_cameras();

    MFShutdown();
    CoUninitialize();
}
