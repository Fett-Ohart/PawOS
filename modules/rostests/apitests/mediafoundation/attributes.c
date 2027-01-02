/*
 * PROJECT:     PawOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for MFSerializeAttributesToStream and MFDeserializeAttributesFromStream
 */

#define COBJMACROS

#include <stdarg.h>
#include <stdio.h>
#include "windef.h"
#include "winbase.h"
#include "initguid.h"
#include "mfapi.h"
#include "mfidl.h"
#include "mferror.h"

#include "wine/test.h"

DEFINE_GUID(KEY_UINT32,  0x11111111, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1);
DEFINE_GUID(KEY_UINT64,  0x22222222, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1);
DEFINE_GUID(KEY_DOUBLE,  0x33333333, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1);
DEFINE_GUID(KEY_GUID,    0x44444444, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1);
DEFINE_GUID(KEY_STRING,  0x55555555, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1);
DEFINE_GUID(KEY_BLOB,    0x66666666, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1);
DEFINE_GUID(KEY_OBJECT,  0x77777777, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1);
DEFINE_GUID(KEY_OTHER,   0x88888888, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1);

static const BYTE blob[] = {1, 2, 3, 0, 5};

static IMFAttributes *create_store(IUnknown *object)
{
    IMFAttributes *attributes;
    HRESULT hr;

    hr = MFCreateAttributes(&attributes, 0);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    IMFAttributes_SetUINT32(attributes, &KEY_UINT32, 123);
    /* In the middle, so that it has to be skipped rather than left off the end */
    if (object) IMFAttributes_SetUnknown(attributes, &KEY_OBJECT, object);
    IMFAttributes_SetUINT64(attributes, &KEY_UINT64, 0x123456789abcdefull);
    IMFAttributes_SetDouble(attributes, &KEY_DOUBLE, 0.5);
    IMFAttributes_SetGUID(attributes, &KEY_GUID, &IID_IMFAttributes);
    IMFAttributes_SetString(attributes, &KEY_STRING, L"Paw \x2665");
    IMFAttributes_SetBlob(attributes, &KEY_BLOB, blob, sizeof(blob));
    return attributes;
}

#define check_store(a, b) check_store_(__LINE__, a, b)
static void check_store_(int line, IMFAttributes *attributes, UINT32 expected_count)
{
    UINT32 value32 = 0, count = 0, length;
    WCHAR string[16] = {0};
    UINT64 value64 = 0;
    BYTE buffer[16];
    double f = 0.0;
    GUID guid;
    HRESULT hr;

    IMFAttributes_GetCount(attributes, &count);
    ok_(__FILE__, line)(count == expected_count, "Unexpected count %u.\n", count);
    hr = IMFAttributes_GetUINT32(attributes, &KEY_UINT32, &value32);
    ok_(__FILE__, line)(hr == S_OK && value32 == 123, "Unexpected UINT32, hr %#lx.\n", hr);
    hr = IMFAttributes_GetUINT64(attributes, &KEY_UINT64, &value64);
    ok_(__FILE__, line)(hr == S_OK && value64 == 0x123456789abcdefull, "Unexpected UINT64, hr %#lx.\n", hr);
    hr = IMFAttributes_GetDouble(attributes, &KEY_DOUBLE, &f);
    ok_(__FILE__, line)(hr == S_OK && f == 0.5, "Unexpected double, hr %#lx.\n", hr);
    hr = IMFAttributes_GetGUID(attributes, &KEY_GUID, &guid);
    ok_(__FILE__, line)(hr == S_OK && IsEqualGUID(&guid, &IID_IMFAttributes), "Unexpected GUID, hr %#lx.\n", hr);
    hr = IMFAttributes_GetString(attributes, &KEY_STRING, string, ARRAY_SIZE(string), NULL);
    ok_(__FILE__, line)(hr == S_OK && !wcscmp(string, L"Paw \x2665"), "Unexpected string, hr %#lx.\n", hr);
    hr = IMFAttributes_GetBlob(attributes, &KEY_BLOB, buffer, sizeof(buffer), &length);
    ok_(__FILE__, line)(hr == S_OK && length == sizeof(blob) && !memcmp(buffer, blob, length),
            "Unexpected blob, hr %#lx.\n", hr);
}

static void rewind_stream(IStream *stream)
{
    LARGE_INTEGER zero = {{0}};
    HRESULT hr = IStream_Seek(stream, zero, STREAM_SEEK_SET, NULL);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
}

static IStream *create_stream(void)
{
    IStream *stream;
    HRESULT hr = CreateStreamOnHGlobal(NULL, TRUE, &stream);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    return stream;
}

static void test_values(void)
{
    IMFAttributes *src, *dst;
    DWORD marker = 0x21776170;
    IStream *stream;
    UINT32 count;
    HRESULT hr;

    src = create_store(NULL);
    stream = create_stream();

    hr = MFSerializeAttributesToStream(NULL, 0, stream);
    ok(FAILED(hr), "Unexpected hr %#lx.\n", hr);
    hr = MFSerializeAttributesToStream(src, 0, NULL);
    ok(FAILED(hr), "Unexpected hr %#lx.\n", hr);

    /* One after the other, with something else behind them */
    hr = MFSerializeAttributesToStream(src, 0, stream);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    IMFAttributes_DeleteAllItems(src);
    hr = MFSerializeAttributesToStream(src, MF_ATTRIBUTE_SERIALIZE_UNKNOWN_BYREF, stream);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    hr = IStream_Write(stream, &marker, sizeof(marker), NULL);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    IMFAttributes_Release(src);

    rewind_stream(stream);
    hr = MFCreateAttributes(&dst, 0);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    IMFAttributes_SetUINT32(dst, &KEY_OTHER, 1);
    hr = MFDeserializeAttributesFromStream(dst, 0, stream);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    check_store(dst, 6);

    hr = MFDeserializeAttributesFromStream(dst, MF_ATTRIBUTE_SERIALIZE_UNKNOWN_BYREF, stream);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    hr = IMFAttributes_GetCount(dst, &count);
    ok(hr == S_OK && !count, "Unexpected count %u.\n", count);

    marker = 0;
    hr = IStream_Read(stream, &marker, sizeof(marker), NULL);
    ok(hr == S_OK && marker == 0x21776170, "Unexpected marker %#lx.\n", marker);

    IMFAttributes_Release(dst);
    IStream_Release(stream);
}

static void test_broken_stream(void)
{
    IMFAttributes *src, *dst;
    ULARGE_INTEGER size;
    IStream *stream;
    STATSTG stat;
    HRESULT hr;

    src = create_store(NULL);
    dst = create_store(NULL);
    stream = create_stream();

    hr = MFDeserializeAttributesFromStream(dst, 0, stream);
    ok(FAILED(hr), "Unexpected hr %#lx.\n", hr);
    check_store(dst, 6);

    IMFAttributes_SetUINT32(src, &KEY_OTHER, 1);
    hr = MFSerializeAttributesToStream(src, 0, stream);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    hr = IStream_Stat(stream, &stat, STATFLAG_NONAME);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    size.QuadPart = stat.cbSize.QuadPart / 2;
    hr = IStream_SetSize(stream, size);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    rewind_stream(stream);
    hr = MFDeserializeAttributesFromStream(dst, 0, stream);
    ok(FAILED(hr), "Unexpected hr %#lx.\n", hr);
    check_store(dst, 6);

    IStream_Release(stream);
    IMFAttributes_Release(src);
    IMFAttributes_Release(dst);
}

static void test_objects(void)
{
    IMFAttributes *src, *dst, *object;
    IUnknown *unknown;
    IStream *stream;
    HRESULT hr;

    hr = MFCreateAttributes(&object, 0);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    hr = MFCreateAttributes(&dst, 0);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    src = create_store((IUnknown *)object);

    /* Skipped */
    stream = create_stream();
    hr = MFSerializeAttributesToStream(src, 0, stream);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    rewind_stream(stream);
    hr = MFDeserializeAttributesFromStream(dst, MF_ATTRIBUTE_SERIALIZE_UNKNOWN_BYREF, stream);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    check_store(dst, 6);
    IStream_Release(stream);

    /* Kept. Within a process the proxy is the object itself. */
    stream = create_stream();
    hr = MFSerializeAttributesToStream(src, MF_ATTRIBUTE_SERIALIZE_UNKNOWN_BYREF, stream);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    rewind_stream(stream);
    hr = MFDeserializeAttributesFromStream(dst, MF_ATTRIBUTE_SERIALIZE_UNKNOWN_BYREF, stream);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    check_store(dst, 7);
    hr = IMFAttributes_GetUnknown(dst, &KEY_OBJECT, &IID_IUnknown, (void **)&unknown);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        ok(unknown == (IUnknown *)object, "Unexpected object %p.\n", unknown);
        IUnknown_Release(unknown);
    }
    IStream_Release(stream);

    /* Written, but not asked for */
    stream = create_stream();
    hr = MFSerializeAttributesToStream(src, MF_ATTRIBUTE_SERIALIZE_UNKNOWN_BYREF, stream);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    rewind_stream(stream);
    hr = MFDeserializeAttributesFromStream(dst, 0, stream);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    check_store(dst, 6);
    IStream_Release(stream);

    IMFAttributes_Release(src);
    IMFAttributes_Release(dst);
    ok(!IMFAttributes_Release(object), "Object is still in use.\n");
}

/* A stream that wants to marshal objects its own way */
struct reference_stream
{
    IStream IStream_iface;
    IMFObjectReferenceStream IMFObjectReferenceStream_iface;
    IStream *stream;
    IUnknown *object;
    unsigned int saved, loaded;
};

static struct reference_stream *impl_from_IStream(IStream *iface)
{
    return CONTAINING_RECORD(iface, struct reference_stream, IStream_iface);
}

static struct reference_stream *impl_from_references(IMFObjectReferenceStream *iface)
{
    return CONTAINING_RECORD(iface, struct reference_stream, IMFObjectReferenceStream_iface);
}

static HRESULT WINAPI stream_QueryInterface(IStream *iface, REFIID riid, void **out)
{
    if (IsEqualIID(riid, &IID_IMFObjectReferenceStream))
        *out = &impl_from_IStream(iface)->IMFObjectReferenceStream_iface;
    else if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_ISequentialStream) || IsEqualIID(riid, &IID_IStream))
        *out = iface;
    else
    {
        *out = NULL;
        return E_NOINTERFACE;
    }
    return S_OK;
}

static ULONG WINAPI stream_AddRef(IStream *iface) { return 2; }
static ULONG WINAPI stream_Release(IStream *iface) { return 1; }
static HRESULT WINAPI stream_Read(IStream *iface, void *data, ULONG size, ULONG *length)
{
    return IStream_Read(impl_from_IStream(iface)->stream, data, size, length);
}
static HRESULT WINAPI stream_Write(IStream *iface, const void *data, ULONG size, ULONG *length)
{
    return IStream_Write(impl_from_IStream(iface)->stream, data, size, length);
}
static HRESULT WINAPI stream_Seek(IStream *iface, LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER *position)
{
    return IStream_Seek(impl_from_IStream(iface)->stream, move, origin, position);
}
static HRESULT WINAPI stream_SetSize(IStream *iface, ULARGE_INTEGER size) { return E_NOTIMPL; }
static HRESULT WINAPI stream_CopyTo(IStream *iface, IStream *dst, ULARGE_INTEGER size, ULARGE_INTEGER *read,
        ULARGE_INTEGER *written) { return E_NOTIMPL; }
static HRESULT WINAPI stream_Commit(IStream *iface, DWORD flags) { return E_NOTIMPL; }
static HRESULT WINAPI stream_Revert(IStream *iface) { return E_NOTIMPL; }
static HRESULT WINAPI stream_LockRegion(IStream *iface, ULARGE_INTEGER offset, ULARGE_INTEGER size, DWORD type)
        { return E_NOTIMPL; }
static HRESULT WINAPI stream_UnlockRegion(IStream *iface, ULARGE_INTEGER offset, ULARGE_INTEGER size, DWORD type)
        { return E_NOTIMPL; }
static HRESULT WINAPI stream_Stat(IStream *iface, STATSTG *stat, DWORD flags) { return E_NOTIMPL; }
static HRESULT WINAPI stream_Clone(IStream *iface, IStream **out) { return E_NOTIMPL; }

static const IStreamVtbl stream_vtbl =
{
    stream_QueryInterface, stream_AddRef, stream_Release, stream_Read, stream_Write, stream_Seek, stream_SetSize,
    stream_CopyTo, stream_Commit, stream_Revert, stream_LockRegion, stream_UnlockRegion, stream_Stat, stream_Clone,
};

static HRESULT WINAPI references_QueryInterface(IMFObjectReferenceStream *iface, REFIID riid, void **out)
{
    return stream_QueryInterface(&impl_from_references(iface)->IStream_iface, riid, out);
}
static ULONG WINAPI references_AddRef(IMFObjectReferenceStream *iface) { return 2; }
static ULONG WINAPI references_Release(IMFObjectReferenceStream *iface) { return 1; }

static HRESULT WINAPI references_SaveReference(IMFObjectReferenceStream *iface, REFIID riid, IUnknown *object)
{
    struct reference_stream *stream = impl_from_references(iface);
    ok(object == stream->object, "Unexpected object %p.\n", object);
    stream->saved++;
    return S_OK;
}

static HRESULT WINAPI references_LoadReference(IMFObjectReferenceStream *iface, REFIID riid, void **object)
{
    struct reference_stream *stream = impl_from_references(iface);
    stream->loaded++;
    return IUnknown_QueryInterface(stream->object, riid, object);
}

static const IMFObjectReferenceStreamVtbl references_vtbl =
{
    references_QueryInterface, references_AddRef, references_Release, references_SaveReference, references_LoadReference,
};

static void test_reference_stream(void)
{
    struct reference_stream stream = {{&stream_vtbl}, {&references_vtbl}};
    IMFAttributes *src, *dst, *object;
    HRESULT hr;

    hr = MFCreateAttributes(&object, 0);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    hr = MFCreateAttributes(&dst, 0);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    src = create_store((IUnknown *)object);
    stream.object = (IUnknown *)object;
    stream.stream = create_stream();

    hr = MFSerializeAttributesToStream(src, MF_ATTRIBUTE_SERIALIZE_UNKNOWN_BYREF, &stream.IStream_iface);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    ok(stream.saved == 1, "Saved %u times.\n", stream.saved);
    rewind_stream(stream.stream);
    hr = MFDeserializeAttributesFromStream(dst, MF_ATTRIBUTE_SERIALIZE_UNKNOWN_BYREF, &stream.IStream_iface);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    ok(stream.loaded == 1, "Loaded %u times.\n", stream.loaded);
    check_store(dst, 7);

    IStream_Release(stream.stream);
    IMFAttributes_Release(src);
    IMFAttributes_Release(dst);
    ok(!IMFAttributes_Release(object), "Object is still in use.\n");
}

/* What the functions are for: the other half runs in another process */
static void test_other_process(const char *program)
{
    WCHAR directory[MAX_PATH], path[MAX_PATH];
    char command[2 * MAX_PATH + 32];
    PROCESS_INFORMATION process;
    STARTUPINFOA startup = {sizeof(startup)};
    IMFAttributes *src, *object;
    DWORD written, exit_code = ~0u;
    IStream *stream;
    HGLOBAL global;
    STATSTG stat;
    HANDLE file;
    HRESULT hr;
    BOOL ret;

    hr = MFCreateAttributes(&object, 0);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    src = create_store((IUnknown *)object);
    stream = create_stream();
    hr = MFSerializeAttributesToStream(src, MF_ATTRIBUTE_SERIALIZE_UNKNOWN_BYREF, stream);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    hr = GetHGlobalFromStream(stream, &global);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    hr = IStream_Stat(stream, &stat, STATFLAG_NONAME);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);

    GetTempPathW(ARRAY_SIZE(directory), directory);
    GetTempFileNameW(directory, L"mfa", 0, path);
    file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    ok(file != INVALID_HANDLE_VALUE, "Can't create %s.\n", debugstr_w(path));
    ret = WriteFile(file, GlobalLock(global), stat.cbSize.LowPart, &written, NULL);
    ok(ret && written == stat.cbSize.LowPart, "Can't write, error %lu.\n", GetLastError());
    GlobalUnlock(global);
    CloseHandle(file);

    sprintf(command, "\"%s\" attributes \"%ls\"", program, path);
    ret = CreateProcessA(NULL, command, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &process);
    ok(ret, "Can't start %s, error %lu.\n", command, GetLastError());
    if (ret)
    {
        ok(WaitForSingleObject(process.hProcess, 30000) == WAIT_OBJECT_0, "The other process hangs.\n");
        GetExitCodeProcess(process.hProcess, &exit_code);
        ok(!exit_code, "The other process counted %lu failures.\n", exit_code);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }

    DeleteFileW(path);
    IStream_Release(stream);
    IMFAttributes_Release(src);
    IMFAttributes_Release(object);
}

static void other_process(const char *path)
{
    IMFAttributes *dst;
    IUnknown *unknown;
    BYTE buffer[4096];
    IStream *stream;
    HANDLE file;
    DWORD size = 0;
    HRESULT hr;

    file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    ok(file != INVALID_HANDLE_VALUE, "Can't open %s.\n", path);
    ok(ReadFile(file, buffer, sizeof(buffer), &size, NULL) && size, "Can't read, error %lu.\n", GetLastError());
    CloseHandle(file);

    stream = create_stream();
    IStream_Write(stream, buffer, size, NULL);
    rewind_stream(stream);
    hr = MFCreateAttributes(&dst, 0);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    hr = MFDeserializeAttributesFromStream(dst, MF_ATTRIBUTE_SERIALIZE_UNKNOWN_BYREF, stream);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    check_store(dst, 7);
    hr = IMFAttributes_GetUnknown(dst, &KEY_OBJECT, &IID_IUnknown, (void **)&unknown);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr)) IUnknown_Release(unknown);
    IMFAttributes_Release(dst);
    IStream_Release(stream);
}

START_TEST(attributes)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    HRESULT hr;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    hr = MFStartup(MF_VERSION, MFSTARTUP_FULL);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);

    if (argc > 2)
        other_process(argv[2]);
    else
    {
        test_values();
        test_broken_stream();
        test_objects();
        test_reference_stream();
        test_other_process(argv[0]);
    }

    MFShutdown();
    CoUninitialize();
}
