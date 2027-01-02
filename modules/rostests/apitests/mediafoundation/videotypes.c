/*
 * PROJECT:     PawOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for MFCreateVideoMediaTypeFromVideoInfoHeader(2), MFInitVideoFormat,
 *              MFGetUncompressedVideoFormat and MFCalculateBitmapImageSize
 */

#define COBJMACROS

#include <stdarg.h>
#include "windef.h"
#include "winbase.h"
#include "wingdi.h"
#include "ole2.h"
#include "ks.h"
#include "ksmedia.h"
#include "initguid.h"
#include "d3d9types.h"
#include "mfapi.h"
#include "mfidl.h"
#include "mferror.h"
#include "strmif.h"
#include "dvdmedia.h"

#include "wine/test.h"

#define RATIO(a, b) ((UINT64)(a) << 32 | (b))

#define check_uint32(a, b, c) check_uint32_(__LINE__, (IMFMediaType *)(a), &b, #b, c)
static void check_uint32_(int line, IMFMediaType *type, const GUID *key, const char *name, UINT32 expected)
{
    UINT32 value = 0xdeadbeef;
    HRESULT hr = IMFMediaType_GetUINT32(type, key, &value);
    ok_(__FILE__, line)(hr == S_OK && value == expected, "%s is %#x, expected %#x, hr %#lx.\n", name, value, expected, hr);
}

#define check_uint64(a, b, c) check_uint64_(__LINE__, (IMFMediaType *)(a), &b, #b, c)
static void check_uint64_(int line, IMFMediaType *type, const GUID *key, const char *name, UINT64 expected)
{
    UINT64 value = 0;
    HRESULT hr = IMFMediaType_GetUINT64(type, key, &value);
    ok_(__FILE__, line)(hr == S_OK && value == expected, "%s is %u:%u, hr %#lx.\n", name, (UINT)(value >> 32), (UINT)value, hr);
}

#define check_subtype(a, b) check_subtype_(__LINE__, (IMFMediaType *)(a), b)
static void check_subtype_(int line, IMFMediaType *type, const GUID *expected)
{
    GUID guid = {0};
    HRESULT hr = IMFMediaType_GetGUID(type, &MF_MT_MAJOR_TYPE, &guid);
    ok_(__FILE__, line)(hr == S_OK && IsEqualGUID(&guid, &MFMediaType_Video), "Unexpected major type %s.\n", debugstr_guid(&guid));
    hr = IMFMediaType_GetGUID(type, &MF_MT_SUBTYPE, &guid);
    ok_(__FILE__, line)(hr == S_OK && IsEqualGUID(&guid, expected), "Unexpected subtype %s.\n", debugstr_guid(&guid));
}

static void init_bitmap(KS_BITMAPINFOHEADER *bih, LONG width, LONG height, WORD bits, DWORD compression)
{
    bih->biSize = sizeof(*bih);
    bih->biWidth = width;
    bih->biHeight = height;
    bih->biPlanes = 1;
    bih->biBitCount = bits;
    bih->biCompression = compression;
}

static void test_video_info_header(void)
{
    struct
    {
        KS_VIDEOINFOHEADER header;
        DWORD masks[3];
    } vih = {{{0}}};
    IMFVideoMediaType *type;
    HRESULT hr;

    init_bitmap(&vih.header.bmiHeader, 320, 240, 32, BI_RGB);
    vih.header.AvgTimePerFrame = 400000;

    hr = MFCreateVideoMediaTypeFromVideoInfoHeader(NULL, sizeof(vih.header), 1, 1, MFVideoInterlace_Progressive, 0, NULL, &type);
    ok(FAILED(hr), "Unexpected hr %#lx.\n", hr);
    hr = MFCreateVideoMediaTypeFromVideoInfoHeader(&vih.header, sizeof(vih.header) - 1, 1, 1, MFVideoInterlace_Progressive,
            0, NULL, &type);
    ok(FAILED(hr), "Unexpected hr %#lx.\n", hr);

    /* Lines from the bottom to the top */
    hr = MFCreateVideoMediaTypeFromVideoInfoHeader(&vih.header, sizeof(vih.header), 10, 11,
            MFVideoInterlace_FieldInterleavedLowerFirst,
            MFVideoFlag_PAD_TO_16x9 | MFVideoFlag_SrcContentHint235_1 | MFVideoFlag_DigitallyProtected, NULL, &type);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    if (FAILED(hr)) return;
    check_subtype(type, &MFVideoFormat_RGB32);
    check_uint64(type, MF_MT_FRAME_SIZE, RATIO(320, 240));
    check_uint64(type, MF_MT_FRAME_RATE, RATIO(25, 1));
    check_uint64(type, MF_MT_PIXEL_ASPECT_RATIO, RATIO(10, 11));
    check_uint32(type, MF_MT_INTERLACE_MODE, MFVideoInterlace_FieldInterleavedLowerFirst);
    check_uint32(type, MF_MT_DEFAULT_STRIDE, -1280);
    check_uint32(type, MF_MT_PAD_CONTROL_FLAGS, MFVideoFlag_PAD_TO_16x9);
    check_uint32(type, MF_MT_SOURCE_CONTENT_HINT, MFVideoFlag_SrcContentHint235_1 >> 2);
    check_uint32(type, MF_MT_DRM_FLAGS, MFVideoFlag_DigitallyProtected >> 5);
    IMFVideoMediaType_Release(type);

    /* From the top, and a flag in the upper half shows that the 64 bit argument arrives */
    vih.header.bmiHeader.biHeight = -240;
    hr = MFCreateVideoMediaTypeFromVideoInfoHeader(&vih.header, sizeof(vih.header), 1, 1, MFVideoInterlace_Progressive,
            (QWORD)1 << 40, NULL, &type);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    check_uint32(type, MF_MT_DEFAULT_STRIDE, 1280);
    check_uint64(type, MF_MT_FRAME_SIZE, RATIO(320, 240));
    hr = IMFVideoMediaType_GetItem(type, &MF_MT_PAD_CONTROL_FLAGS, NULL);
    ok(hr == MF_E_ATTRIBUTENOTFOUND, "Unexpected hr %#lx.\n", hr);
    IMFVideoMediaType_Release(type);

    /* The subtype from biCompression */
    init_bitmap(&vih.header.bmiHeader, 320, 240, 12, MAKEFOURCC('N','V','1','2'));
    hr = MFCreateVideoMediaTypeFromVideoInfoHeader(&vih.header, sizeof(vih.header), 1, 1, MFVideoInterlace_Progressive, 0, NULL, &type);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    check_subtype(type, &MFVideoFormat_NV12);
    IMFVideoMediaType_Release(type);

    init_bitmap(&vih.header.bmiHeader, 320, 240, 24, MAKEFOURCC('H','2','6','4'));
    hr = MFCreateVideoMediaTypeFromVideoInfoHeader(&vih.header, sizeof(vih.header), 1, 1, MFVideoInterlace_Progressive, 0, NULL, &type);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    check_subtype(type, &MFVideoFormat_H264);
    IMFVideoMediaType_Release(type);

    /* Or from the masks */
    init_bitmap(&vih.header.bmiHeader, 320, 240, 16, BI_BITFIELDS);
    vih.masks[0] = 0xf800;
    vih.masks[1] = 0x07e0;
    vih.masks[2] = 0x001f;
    hr = MFCreateVideoMediaTypeFromVideoInfoHeader(&vih.header, FIELD_OFFSET(KS_VIDEOINFOHEADER, bmiHeader)
            + sizeof(vih.header.bmiHeader) + sizeof(vih.masks), 1, 1, MFVideoInterlace_Progressive, 0, NULL, &type);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    if (SUCCEEDED(hr))
    {
        check_subtype(type, &MFVideoFormat_RGB565);
        IMFVideoMediaType_Release(type);
    }

    /* A given one wins */
    hr = MFCreateVideoMediaTypeFromVideoInfoHeader(&vih.header, sizeof(vih.header), 1, 1, MFVideoInterlace_Progressive, 0,
            &MFVideoFormat_RGB555, &type);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    check_subtype(type, &MFVideoFormat_RGB555);
    IMFVideoMediaType_Release(type);
}

static void test_video_info_header2(void)
{
    KS_VIDEOINFOHEADER2 vih = {{0}};
    IMFVideoMediaType *type;
    HRESULT hr;

    init_bitmap(&vih.bmiHeader, 720, 480, 16, MAKEFOURCC('Y','U','Y','2'));
    vih.AvgTimePerFrame = 333667;
    vih.dwPictAspectRatioX = 4;
    vih.dwPictAspectRatioY = 3;
    vih.dwInterlaceFlags = AMINTERLACE_IsInterlaced | AMINTERLACE_Field1First;
    vih.dwControlFlags = AMCONTROL_USED | AMCONTROL_PAD_TO_4x3;

    hr = MFCreateVideoMediaTypeFromVideoInfoHeader2(NULL, sizeof(vih), 0, NULL, &type);
    ok(FAILED(hr), "Unexpected hr %#lx.\n", hr);
    hr = MFCreateVideoMediaTypeFromVideoInfoHeader2(&vih, sizeof(vih) - 1, 0, NULL, &type);
    ok(FAILED(hr), "Unexpected hr %#lx.\n", hr);

    hr = MFCreateVideoMediaTypeFromVideoInfoHeader2(&vih, sizeof(vih), MFVideoFlag_AnalogProtected, NULL, &type);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    if (FAILED(hr)) return;
    check_subtype(type, &MFVideoFormat_YUY2);
    check_uint64(type, MF_MT_FRAME_SIZE, RATIO(720, 480));
    check_uint64(type, MF_MT_FRAME_RATE, RATIO(30000, 1001));
    check_uint64(type, MF_MT_PIXEL_ASPECT_RATIO, RATIO(8, 9));
    check_uint32(type, MF_MT_INTERLACE_MODE, MFVideoInterlace_FieldInterleavedLowerFirst);
    check_uint32(type, MF_MT_PAD_CONTROL_FLAGS, MFVideoFlag_PAD_TO_4x3);
    check_uint32(type, MF_MT_DRM_FLAGS, MFVideoFlag_AnalogProtected >> 5);
    IMFVideoMediaType_Release(type);

    /* The shape is that of the source rectangle, when there is one */
    vih.rcSource.left = 8;
    vih.rcSource.right = 712;
    vih.rcSource.bottom = 480;
    vih.dwInterlaceFlags = AMINTERLACE_IsInterlaced | AMINTERLACE_1FieldPerSample;
    hr = MFCreateVideoMediaTypeFromVideoInfoHeader2(&vih, sizeof(vih), 0, NULL, &type);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    check_uint64(type, MF_MT_PIXEL_ASPECT_RATIO, RATIO(10, 11));
    check_uint32(type, MF_MT_INTERLACE_MODE, MFVideoInterlace_FieldSingleUpper);
    IMFVideoMediaType_Release(type);

    vih.dwInterlaceFlags = 0;
    hr = MFCreateVideoMediaTypeFromVideoInfoHeader2(&vih, sizeof(vih), 0, &MFVideoFormat_UYVY, &type);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    check_subtype(type, &MFVideoFormat_UYVY);
    check_uint32(type, MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    IMFVideoMediaType_Release(type);
}

static void test_standard_formats(void)
{
    static const struct
    {
        MFStandardVideoFormat type;
        UINT32 width, height, rate, scale;
        BOOL progressive;
    }
    tests[] =
    {
        { MFStdVideoFormat_NTSC, 720, 480, 30000, 1001 },
        { MFStdVideoFormat_PAL, 720, 576, 25, 1 },
        { MFStdVideoFormat_DVD_NTSC, 720, 480, 30000, 1001 },
        { MFStdVideoFormat_DVD_PAL, 720, 576, 25, 1 },
        { MFStdVideoFormat_DV_PAL, 720, 576, 25, 1 },
        { MFStdVideoFormat_DV_NTSC, 720, 480, 30000, 1001 },
        { MFStdVideoFormat_ATSC_SD480i, 720, 480, 30000, 1001 },
        { MFStdVideoFormat_ATSC_HD1080i, 1920, 1080, 30000, 1001 },
        { MFStdVideoFormat_ATSC_HD720p, 1280, 720, 60000, 1001, TRUE },
    };
    MFVIDEOFORMAT format;
    IMFMediaType *type;
    unsigned int i;
    HRESULT hr;

    hr = MFInitVideoFormat(NULL, MFStdVideoFormat_NTSC);
    ok(FAILED(hr), "Unexpected hr %#lx.\n", hr);
    hr = MFInitVideoFormat(&format, MFStdVideoFormat_reserved);
    ok(FAILED(hr), "Unexpected hr %#lx.\n", hr);
    hr = MFInitVideoFormat(&format, MFStdVideoFormat_ATSC_HD720p + 1);
    ok(FAILED(hr), "Unexpected hr %#lx.\n", hr);

    for (i = 0; i < ARRAY_SIZE(tests); ++i)
    {
        winetest_push_context("Format %u", tests[i].type);
        memset(&format, 0xcc, sizeof(format));
        hr = MFInitVideoFormat(&format, tests[i].type);
        ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
        ok(format.dwSize == sizeof(format), "Unexpected size %lu.\n", format.dwSize);

        /* As the documentation does it */
        hr = MFCreateMediaType(&type);
        ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
        hr = MFInitMediaTypeFromMFVideoFormat(type, &format, sizeof(format));
        ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
        check_uint64(type, MF_MT_FRAME_SIZE, RATIO(tests[i].width, tests[i].height));
        check_uint64(type, MF_MT_FRAME_RATE, RATIO(tests[i].rate, tests[i].scale));
        ok((format.videoInfo.InterlaceMode == MFVideoInterlace_Progressive) == tests[i].progressive,
                "Unexpected interlace mode %d.\n", format.videoInfo.InterlaceMode);
        IMFMediaType_Release(type);
        winetest_pop_context();
    }
}

static void test_uncompressed_format(void)
{
    static const struct
    {
        const GUID *subtype;
        DWORD format;
    }
    tests[] =
    {
        { &MFVideoFormat_RGB32, D3DFMT_X8R8G8B8 },
        { &MFVideoFormat_ARGB32, D3DFMT_A8R8G8B8 },
        { &MFVideoFormat_RGB565, D3DFMT_R5G6B5 },
        { &MFVideoFormat_NV12, MAKEFOURCC('N','V','1','2') },
        { &MFVideoFormat_YUY2, MAKEFOURCC('Y','U','Y','2') },
        { &MFVideoFormat_H264, D3DFMT_UNKNOWN },
        { &MFVideoFormat_WMV3, D3DFMT_UNKNOWN },
        { &IID_IUnknown, D3DFMT_UNKNOWN },
    };
    MFVIDEOFORMAT format;
    unsigned int i;
    DWORD ret;

    for (i = 0; i < ARRAY_SIZE(tests); ++i)
    {
        memset(&format, 0, sizeof(format));
        format.dwSize = sizeof(format);
        format.guidFormat = *tests[i].subtype;
        ret = MFGetUncompressedVideoFormat(&format);
        ok(ret == tests[i].format, "%u: Unexpected format %#lx.\n", i, ret);
    }
}

static void test_bitmap_image_size(void)
{
    static const struct
    {
        LONG width, height;
        WORD bits;
        DWORD compression;
        UINT32 size;
        BOOL known;
    }
    tests[] =
    {
        { 1, 1, 1, BI_RGB, 4, TRUE },
        { 33, 2, 1, BI_RGB, 16, TRUE },
        { 3, 5, 8, BI_RGB, 20, TRUE },
        { 3, 5, 16, BI_RGB, 40, TRUE },
        { 3, 5, 24, BI_RGB, 60, TRUE },
        { 3, -5, 24, BI_RGB, 60, TRUE },
        { 3, 5, 32, BI_RGB, 60, TRUE },
        { 3, 5, 16, BI_BITFIELDS, 40, TRUE },
        { 320, 240, 12, MAKEFOURCC('N','V','1','2'), 115200, TRUE },
        { 320, 240, 16, MAKEFOURCC('Y','U','Y','2'), 153600, TRUE },
        { 320, 240, 24, MAKEFOURCC('H','2','6','4'), 0, FALSE },
    };
    struct
    {
        BITMAPINFOHEADER header;
        DWORD masks[3];
    } bitmap = {{0}, {0xf800, 0x07e0, 0x001f}};
    unsigned int i;
    UINT32 size;
    BOOL known;
    HRESULT hr;

    for (i = 0; i < ARRAY_SIZE(tests); ++i)
    {
        init_bitmap((KS_BITMAPINFOHEADER *)&bitmap.header, tests[i].width, tests[i].height, tests[i].bits, tests[i].compression);
        size = 0xdeadbeef;
        known = 0xdeadbeef;
        hr = MFCalculateBitmapImageSize(&bitmap.header, sizeof(bitmap), &size, &known);
        ok(hr == S_OK, "%u: Unexpected hr %#lx.\n", i, hr);
        ok(known == tests[i].known, "%u: Unexpected answer %d.\n", i, known);
        if (tests[i].known) ok(size == tests[i].size, "%u: Unexpected size %u.\n", i, size);
        hr = MFCalculateBitmapImageSize(&bitmap.header, sizeof(bitmap), &size, NULL);
        ok(hr == S_OK, "%u: Unexpected hr %#lx.\n", i, hr);
    }

    /* Masks missing */
    init_bitmap((KS_BITMAPINFOHEADER *)&bitmap.header, 3, 5, 16, BI_BITFIELDS);
    hr = MFCalculateBitmapImageSize(&bitmap.header, sizeof(bitmap.header), &size, &known);
    ok(hr == E_INVALIDARG, "Unexpected hr %#lx.\n", hr);
    /* Not video */
    init_bitmap((KS_BITMAPINFOHEADER *)&bitmap.header, 3, 5, 24, BI_JPEG);
    hr = MFCalculateBitmapImageSize(&bitmap.header, sizeof(bitmap), &size, &known);
    ok(hr == E_INVALIDARG, "Unexpected hr %#lx.\n", hr);
    /* Too small a buffer, too large a picture */
    init_bitmap((KS_BITMAPINFOHEADER *)&bitmap.header, 3, 5, 24, BI_RGB);
    hr = MFCalculateBitmapImageSize(&bitmap.header, sizeof(bitmap.header) - 1, &size, &known);
    ok(hr == E_INVALIDARG, "Unexpected hr %#lx.\n", hr);
    init_bitmap((KS_BITMAPINFOHEADER *)&bitmap.header, 0x10000, 0x10000, 32, BI_RGB);
    hr = MFCalculateBitmapImageSize(&bitmap.header, sizeof(bitmap), &size, &known);
    ok(FAILED(hr), "Unexpected hr %#lx.\n", hr);
}

/* evr.dll has some of them too, and sends them on */
static void test_evr(void)
{
    HRESULT (WINAPI *init_video_format)(MFVIDEOFORMAT *format, MFStandardVideoFormat type);
    HRESULT (WINAPI *create_type)(const KS_VIDEOINFOHEADER2 *, DWORD, QWORD, const GUID *, IMFVideoMediaType **);
    DWORD (WINAPI *get_format)(const MFVIDEOFORMAT *);
    HMODULE evr = LoadLibraryA("evr.dll");
    KS_VIDEOINFOHEADER2 vih = {{0}};
    IMFVideoMediaType *type;
    MFVIDEOFORMAT format;
    HRESULT hr;

    ok(!!evr, "No evr.dll, error %lu.\n", GetLastError());
    if (!evr) return;
    init_video_format = (void *)GetProcAddress(evr, "MFInitVideoFormat");
    create_type = (void *)GetProcAddress(evr, "MFCreateVideoMediaTypeFromVideoInfoHeader2");
    get_format = (void *)GetProcAddress(evr, "MFGetUncompressedVideoFormat");
    ok(init_video_format && create_type && get_format, "Functions missing.\n");
    if (init_video_format && create_type && get_format)
    {
        hr = init_video_format(&format, MFStdVideoFormat_PAL);
        ok(hr == S_OK && format.videoInfo.dwHeight == 576, "Unexpected hr %#lx.\n", hr);
        format.guidFormat = MFVideoFormat_NV12;
        ok(get_format(&format) == MFVideoFormat_NV12.Data1, "Unexpected format.\n");
        init_bitmap(&vih.bmiHeader, 720, 480, 16, MAKEFOURCC('Y','U','Y','2'));
        hr = create_type(&vih, sizeof(vih), 0, NULL, &type);
        ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
        if (SUCCEEDED(hr)) IMFVideoMediaType_Release(type);
    }
    FreeLibrary(evr);
}

START_TEST(videotypes)
{
    HRESULT hr;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    hr = MFStartup(MF_VERSION, MFSTARTUP_FULL);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);

    test_video_info_header();
    test_video_info_header2();
    test_standard_formats();
    test_uncompressed_format();
    test_bitmap_image_size();
    test_evr();

    MFShutdown();
    CoUninitialize();
}
