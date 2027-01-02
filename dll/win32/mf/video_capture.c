/*
 * PROJECT:     PawOS Media Foundation
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Cameras as media sources, on top of the camera driver (pawcam.sys)
 */

#define COBJMACROS

#include <stdarg.h>
#include "windef.h"
#include "winbase.h"
#include "ole2.h"
#include "strmif.h"
#include "ks.h"
#include "ksmedia.h"
#include "vfwmsgs.h"

#include "mf_private.h"
#include <initguid.h>
#include <camclient.h>

WINE_DEFAULT_DEBUG_CHANNEL(mfplat);

/* Not in our headers */
#ifndef E_PROP_ID_UNSUPPORTED
#define E_PROP_ID_UNSUPPORTED ((HRESULT)0x80070490)
#endif
DEFINE_GUID(MFSampleExtension_DeviceTimestamp, 0x8f3e35e7, 0x2dcd, 0x4887, 0x86, 0x22, 0x2a, 0x58, 0xba, 0xa6, 0x52, 0xb0);
DEFINE_GUID(MF_DEVICESTREAM_FRAMESERVER_SHARED, 0x1cb378e9, 0xb279, 0x41d4, 0xaf, 0x97, 0x34, 0xa2, 0x43, 0xe6, 0x83, 0x20);
DEFINE_GUID(MF_DEVICESTREAM_STREAM_CATEGORY, 0x2939e7b8, 0xa62e, 0x4579, 0xb6, 0x74, 0xd4, 0x07, 0x3d, 0xfa, 0xbb, 0xba);
DEFINE_GUID(MF_DEVICESTREAM_STREAM_ID, 0x11bd5120, 0xd124, 0x446b, 0x88, 0xe6, 0x17, 0x06, 0x02, 0x57, 0xff, 0xf9);
DEFINE_GUID(MF_MEDIASOURCE_SERVICE, 0xf09992f7, 0x9fba, 0x4c4a, 0xa3, 0x7f, 0x8c, 0x47, 0xb4, 0xe1, 0xdf, 0xe7);
DEFINE_GUID(KSCATEGORY_VIDEO_CAMERA, 0xE5323777, 0xF976, 0x4F5B, 0x9B, 0x55, 0xB9, 0x46, 0x99, 0xC4, 0x6E, 0x44);

#define MAX_TOKENS 64

struct camera_type
{
    UINT format;                /* of the camera */
    GUID subtype;
    enum { AS_IS, TO_NV12, TO_RGB32 } convert;
    IMFMediaType *type;
};

struct camera_source
{
    IMFMediaSourceEx IMFMediaSourceEx_iface;
    IMFMediaStream IMFMediaStream_iface;
    IMFGetService IMFGetService_iface;
    IAMVideoProcAmp IAMVideoProcAmp_iface;
    IAMCameraControl IAMCameraControl_iface;
    LONG refcount;              /* the stream lives and dies with the source */

    CRITICAL_SECTION cs;
    PCAM_CLIENT client;
    IMFMediaEventQueue *source_events;
    IMFMediaEventQueue *stream_events;
    IMFAttributes *attributes;
    IMFAttributes *stream_attributes;
    IMFStreamDescriptor *descriptor;
    struct camera_type *types;
    UINT type_count;

    enum { STOPPED, RUNNING, SHUT_DOWN } state;
    BOOL seen;                  /* the stream was announced once */
    HANDLE thread;
    volatile LONG quit;
    const struct camera_type *current;
    const struct camera_type *next;     /* the program changed its mind while the camera runs */
    ULONG next_interval;
    IMFMediaTypeHandler *handler;       /* of the running stream, */
    IMFMediaType *media_type;           /* and what it said last */
    LONGLONG clock_offset;
    IUnknown *tokens[MAX_TOKENS];
    UINT token_count;           /* pictures asked for and not delivered yet */
};

static HRESULT hr_from_camera_error(DWORD error)
{
    switch (error)
    {
        case ERROR_SUCCESS: return S_OK;
        case ERROR_BUSY: return MF_E_HW_MFT_FAILED_START_STREAMING;
        case ERROR_ACCESS_DENIED: return E_ACCESSDENIED;
        case ERROR_DEVICE_NOT_CONNECTED: return MF_E_VIDEO_RECORDING_DEVICE_INVALIDATED;
        case ERROR_NOT_SUPPORTED: return E_PROP_ID_UNSUPPORTED;
        default: return HRESULT_FROM_WIN32(error);
    }
}

static struct camera_source *impl_from_IMFMediaSourceEx(IMFMediaSourceEx *iface)
{
    return CONTAINING_RECORD(iface, struct camera_source, IMFMediaSourceEx_iface);
}

static struct camera_source *impl_from_IMFMediaStream(IMFMediaStream *iface)
{
    return CONTAINING_RECORD(iface, struct camera_source, IMFMediaStream_iface);
}

/* Types */

static HRESULT create_type(const PAWCAM_FORMAT *format, struct camera_type *entry)
{
    ULONG interval = format->DefaultInterval ? format->DefaultInterval : 333333;
    ULONG fastest = interval, slowest = interval, i;
    UINT32 size = format->MaxFrameSize;
    IMFMediaType *type;
    LONG stride = 0;
    HRESULT hr;

    switch (entry->convert)
    {
        case TO_NV12:
            entry->subtype = MFVideoFormat_NV12;
            size = format->Width * format->Height * 3 / 2;
            stride = format->Width;
            break;
        case TO_RGB32:
            entry->subtype = MFVideoFormat_RGB32;
            size = format->Width * format->Height * 4;
            stride = format->Width * 4;
            break;
        default:
            entry->subtype = MFVideoFormat_Base;
            entry->subtype.Data1 = format->FourCC;
            /* Planar formats count the lines of the first plane */
            if (format->BitCount == 12) stride = format->Width;
            else if (format->BitCount) stride = format->Width * format->BitCount / 8;
            break;
    }

    for (i = 0; i < (format->IntervalCount ? format->IntervalCount : 2); i++)
    {
        if (!format->Interval[i]) continue;
        fastest = min(fastest, format->Interval[i]);
        slowest = max(slowest, format->Interval[i]);
    }

    if (FAILED(hr = MFCreateMediaType(&type))) return hr;

    IMFMediaType_SetGUID(type, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
    IMFMediaType_SetGUID(type, &MF_MT_SUBTYPE, &entry->subtype);
    IMFMediaType_SetUINT64(type, &MF_MT_FRAME_SIZE, (UINT64)format->Width << 32 | format->Height);
    /* 10,000,000 / 333333 is 30 to everybody but us */
#define RATE(t) ((UINT64)((10000000ull * 100 + (t) / 2) / (t)) << 32 | 100)
#define NICE(t) (RATE(t) >> 32) % 100 ? RATE(t) : ((RATE(t) >> 32) / 100) << 32 | 1
    IMFMediaType_SetUINT64(type, &MF_MT_FRAME_RATE, NICE(interval));
    IMFMediaType_SetUINT64(type, &MF_MT_FRAME_RATE_RANGE_MAX, NICE(fastest));
    IMFMediaType_SetUINT64(type, &MF_MT_FRAME_RATE_RANGE_MIN, NICE(slowest));
#undef NICE
#undef RATE
    IMFMediaType_SetUINT64(type, &MF_MT_PIXEL_ASPECT_RATIO, (UINT64)1 << 32 | 1);
    IMFMediaType_SetUINT32(type, &MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    IMFMediaType_SetUINT32(type, &MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
    if (stride)
    {
        IMFMediaType_SetUINT32(type, &MF_MT_FIXED_SIZE_SAMPLES, TRUE);
        IMFMediaType_SetUINT32(type, &MF_MT_SAMPLE_SIZE, size);
        IMFMediaType_SetUINT32(type, &MF_MT_DEFAULT_STRIDE, stride);
        IMFMediaType_SetUINT32(type, &MF_MT_AVG_BITRATE,
                (UINT32)min((ULONGLONG)size * 8 * 10000000 / interval, MAXLONG));
    }

    entry->type = type;
    return S_OK;
}

static HRESULT create_types(struct camera_source *source)
{
    UINT count = CamFormatCount(source->client), pass, i;
    IMFMediaTypeHandler *handler;
    IMFMediaType **list;
    HRESULT hr = S_OK;

    if (!count) return MF_E_NO_VIDEO_SAMPLE_AVAILABLE;
    if (!(source->types = calloc(count * 3, sizeof(*source->types)))) return E_OUTOFMEMORY;

    /* What the camera sends comes first, then the same translated for
     * programs that don't bring a decoder: Windows does that too. */
    for (pass = AS_IS; pass <= TO_RGB32; pass++)
    {
        for (i = 0; i < count && SUCCEEDED(hr); i++)
        {
            const PAWCAM_FORMAT *format = CamFormat(source->client, i);
            struct camera_type *entry = &source->types[source->type_count];

            if (pass != AS_IS && (!CamCanConvert(format) || (format->Width | format->Height) & 1)) continue;
            if (pass == TO_NV12 && format->FourCC == MFVideoFormat_NV12.Data1) continue;

            entry->format = i;
            entry->convert = pass;
            if (SUCCEEDED(hr = create_type(format, entry)))
                source->type_count++;
        }
    }
    if (FAILED(hr)) return hr;

    if (!(list = calloc(source->type_count, sizeof(*list)))) return E_OUTOFMEMORY;
    for (i = 0; i < source->type_count; i++) list[i] = source->types[i].type;
    hr = MFCreateStreamDescriptor(0, source->type_count, list, &source->descriptor);
    free(list);

    if (SUCCEEDED(hr) && SUCCEEDED(hr = IMFStreamDescriptor_GetMediaTypeHandler(source->descriptor, &handler)))
    {
        hr = IMFMediaTypeHandler_SetCurrentMediaType(handler, source->types[0].type);
        IMFMediaTypeHandler_Release(handler);
    }
    return hr;
}

static const struct camera_type *find_type(struct camera_source *source, IMFMediaType *type, ULONG *interval)
{
    UINT64 size = 0, rate = 0;
    GUID subtype;
    UINT i;

    if (FAILED(IMFMediaType_GetGUID(type, &MF_MT_SUBTYPE, &subtype))) return NULL;
    IMFMediaType_GetUINT64(type, &MF_MT_FRAME_SIZE, &size);

    *interval = 0;
    if (SUCCEEDED(IMFMediaType_GetUINT64(type, &MF_MT_FRAME_RATE, &rate)) && rate >> 32)
        *interval = (ULONG)min((rate & 0xffffffff) * 10000000 / (rate >> 32), MAXLONG);

    for (i = 0; i < source->type_count; i++)
    {
        const PAWCAM_FORMAT *format = CamFormat(source->client, source->types[i].format);

        if (IsEqualGUID(&subtype, &source->types[i].subtype)
                && (!size || size == ((UINT64)format->Width << 32 | format->Height)))
            return &source->types[i];
    }
    return NULL;
}

/* Programs may choose another type while the camera runs. Nobody tells the source about
 * it, so it looks when they ask for the next picture. Called with the lock. */
static void look_for_new_type(struct camera_source *source)
{
    const struct camera_type *type;
    IMFMediaType *media_type;
    ULONG interval;

    if (!source->handler || FAILED(IMFMediaTypeHandler_GetCurrentMediaType(source->handler, &media_type))) return;
    if (media_type != source->media_type)
    {
        if ((type = find_type(source, media_type, &interval)))
        {
            source->next = type;
            source->next_interval = interval;
        }
        if (source->media_type) IMFMediaType_Release(source->media_type);
        IMFMediaType_AddRef(source->media_type = media_type);
    }
    IMFMediaType_Release(media_type);
}

static void forget_type(struct camera_source *source)
{
    if (source->handler) IMFMediaTypeHandler_Release(source->handler);
    if (source->media_type) IMFMediaType_Release(source->media_type);
    source->handler = NULL;
    source->media_type = NULL;
    source->next = NULL;
}

/* Pictures */

static HRESULT create_sample(struct camera_source *source, const BYTE *data, const PAWCAM_FRAME *frame,
        IUnknown *token, IMFSample **ret)
{
    const struct camera_type *type = source->current;
    const PAWCAM_FORMAT *format = CamFormat(source->client, type->format);
    IMFMediaBuffer *buffer;
    IMFSample *sample;
    BOOL good = TRUE;
    DWORD length;
    HRESULT hr;
    BYTE *bits;

    switch (type->convert)
    {
        case TO_NV12: length = format->Width * format->Height * 3 / 2; break;
        case TO_RGB32: length = format->Width * format->Height * 4; break;
        default: length = frame->Size; break;
    }

    /* A plain one: programs lock it and expect the stride of the type */
    if (FAILED(hr = MFCreateAlignedMemoryBuffer(length, MF_16_BYTE_ALIGNMENT, &buffer))) return hr;

    if (SUCCEEDED(hr = IMFMediaBuffer_Lock(buffer, &bits, NULL, NULL)))
    {
        if (type->convert == TO_NV12)
            good = CamToNv12(format, data, frame->Size, bits, format->Width,
                    bits + format->Width * format->Height, format->Width);
        else if (type->convert == TO_RGB32)
            good = CamToBgr(format, data, frame->Size, bits, format->Width * 4, 4);
        else
            memcpy(bits, data, length);
        IMFMediaBuffer_Unlock(buffer);
        hr = good ? IMFMediaBuffer_SetCurrentLength(buffer, length) : MF_E_INVALID_STREAM_DATA;
    }

    if (SUCCEEDED(hr) && SUCCEEDED(hr = MFCreateSample(&sample)))
    {
        IMFSample_AddBuffer(sample, buffer);
        IMFSample_SetSampleTime(sample, frame->Time + source->clock_offset);
        IMFSample_SetSampleDuration(sample, format->DefaultInterval);
        IMFSample_SetUINT32(sample, &MFSampleExtension_CleanPoint, TRUE);
        IMFSample_SetUINT64(sample, &MFSampleExtension_DeviceTimestamp, frame->Time + source->clock_offset);
        if (token) IMFSample_SetUnknown(sample, &MFSampleExtension_Token, token);
        *ret = sample;
    }
    IMFMediaBuffer_Release(buffer);
    return hr;
}

static DWORD WINAPI camera_thread(void *arg)
{
    struct camera_source *source = arg;
    const struct camera_type *next;
    PAWCAM_FRAME frame;
    ULONG interval;
    IMFSample *sample;
    const BYTE *data;
    IUnknown *token;
    DWORD error;
    BOOL wanted;
    HRESULT hr;

    while (!source->quit)
    {
        EnterCriticalSection(&source->cs);
        next = source->next;
        interval = source->next_interval;
        source->next = NULL;
        LeaveCriticalSection(&source->cs);

        error = ERROR_SUCCESS;
        if (next)
        {
            CamStop(source->client);
            if (!(error = CamStart(source->client, next->format, interval))) source->current = next;
        }
        if (!error) error = CamRead(source->client, &data, &frame);
        if (source->quit) break;
        if (error == ERROR_SEM_TIMEOUT) continue;
        if (error)
        {
            WARN("Camera stopped, error %lu.\n", error);
            IMFMediaEventQueue_QueueEventParamVar(source->source_events,
                    error == ERROR_DEVICE_NOT_CONNECTED ? MEVideoCaptureDeviceRemoved : MEError,
                    &GUID_NULL, hr_from_camera_error(error), NULL);
            IMFMediaEventQueue_QueueEventParamVar(source->stream_events, MEError, &GUID_NULL,
                    hr_from_camera_error(error), NULL);
            break;
        }

        /* Nobody waits for this one: it's old when they ask */
        EnterCriticalSection(&source->cs);
        wanted = source->token_count != 0;
        token = source->tokens[0];
        LeaveCriticalSection(&source->cs);
        if (!wanted) continue;

        if (FAILED(hr = create_sample(source, data, &frame, token, &sample)))
        {
            WARN("Lost a picture, hr %#lx.\n", hr);
            continue;
        }

        EnterCriticalSection(&source->cs);
        source->token_count--;
        memmove(source->tokens, source->tokens + 1, source->token_count * sizeof(*source->tokens));
        LeaveCriticalSection(&source->cs);
        if (token) IUnknown_Release(token);

        IMFMediaEventQueue_QueueEventParamUnk(source->stream_events, MEMediaSample, &GUID_NULL,
                S_OK, (IUnknown *)sample);
        IMFSample_Release(sample);
    }
    return 0;
}

/* Called without the lock: the thread takes it */
static void stop_camera(struct camera_source *source)
{
    HANDLE thread;
    UINT i;

    EnterCriticalSection(&source->cs);
    thread = source->thread;
    source->thread = NULL;
    LeaveCriticalSection(&source->cs);

    if (thread)
    {
        source->quit = TRUE;
        CamStop(source->client);
        WaitForSingleObject(thread, INFINITE);
        CloseHandle(thread);
        CamStop(source->client);    /* it may have started another type meanwhile */
    }

    EnterCriticalSection(&source->cs);
    for (i = 0; i < source->token_count; i++)
        if (source->tokens[i]) IUnknown_Release(source->tokens[i]);
    source->token_count = 0;
    forget_type(source);
    LeaveCriticalSection(&source->cs);
}

/* Source */

static HRESULT WINAPI source_QueryInterface(IMFMediaSourceEx *iface, REFIID riid, void **out)
{
    struct camera_source *source = impl_from_IMFMediaSourceEx(iface);

    TRACE("%p, %s, %p.\n", iface, debugstr_guid(riid), out);

    if (IsEqualIID(riid, &IID_IMFMediaSourceEx) || IsEqualIID(riid, &IID_IMFMediaSource)
            || IsEqualIID(riid, &IID_IMFMediaEventGenerator) || IsEqualIID(riid, &IID_IUnknown))
        *out = &source->IMFMediaSourceEx_iface;
    else if (IsEqualIID(riid, &IID_IMFGetService))
        *out = &source->IMFGetService_iface;
    else if (IsEqualIID(riid, &IID_IAMVideoProcAmp))
        *out = &source->IAMVideoProcAmp_iface;
    else if (IsEqualIID(riid, &IID_IAMCameraControl))
        *out = &source->IAMCameraControl_iface;
    else
    {
        WARN("%s, not found.\n", debugstr_guid(riid));
        *out = NULL;
        return E_NOINTERFACE;
    }

    IMFMediaSourceEx_AddRef(iface);
    return S_OK;
}

static ULONG WINAPI source_AddRef(IMFMediaSourceEx *iface)
{
    return InterlockedIncrement(&impl_from_IMFMediaSourceEx(iface)->refcount);
}

static HRESULT WINAPI source_Shutdown(IMFMediaSourceEx *iface);

static ULONG WINAPI source_Release(IMFMediaSourceEx *iface)
{
    struct camera_source *source = impl_from_IMFMediaSourceEx(iface);
    ULONG refcount = InterlockedDecrement(&source->refcount);
    UINT i;

    if (!refcount)
    {
        if (source->source_events && source->stream_events) source_Shutdown(iface);
        for (i = 0; i < source->type_count; i++) IMFMediaType_Release(source->types[i].type);
        free(source->types);
        if (source->descriptor) IMFStreamDescriptor_Release(source->descriptor);
        if (source->attributes) IMFAttributes_Release(source->attributes);
        if (source->stream_attributes) IMFAttributes_Release(source->stream_attributes);
        if (source->source_events) IMFMediaEventQueue_Release(source->source_events);
        if (source->stream_events) IMFMediaEventQueue_Release(source->stream_events);
        if (source->client) CamClose(source->client);
        DeleteCriticalSection(&source->cs);
        free(source);
    }
    return refcount;
}

static HRESULT WINAPI source_GetEvent(IMFMediaSourceEx *iface, DWORD flags, IMFMediaEvent **event)
{
    return IMFMediaEventQueue_GetEvent(impl_from_IMFMediaSourceEx(iface)->source_events, flags, event);
}

static HRESULT WINAPI source_BeginGetEvent(IMFMediaSourceEx *iface, IMFAsyncCallback *callback, IUnknown *state)
{
    return IMFMediaEventQueue_BeginGetEvent(impl_from_IMFMediaSourceEx(iface)->source_events, callback, state);
}

static HRESULT WINAPI source_EndGetEvent(IMFMediaSourceEx *iface, IMFAsyncResult *result, IMFMediaEvent **event)
{
    return IMFMediaEventQueue_EndGetEvent(impl_from_IMFMediaSourceEx(iface)->source_events, result, event);
}

static HRESULT WINAPI source_QueueEvent(IMFMediaSourceEx *iface, MediaEventType type, REFGUID ext, HRESULT hr,
        const PROPVARIANT *value)
{
    return IMFMediaEventQueue_QueueEventParamVar(impl_from_IMFMediaSourceEx(iface)->source_events, type, ext, hr, value);
}

static HRESULT WINAPI source_GetCharacteristics(IMFMediaSourceEx *iface, DWORD *characteristics)
{
    struct camera_source *source = impl_from_IMFMediaSourceEx(iface);

    if (source->state == SHUT_DOWN) return MF_E_SHUTDOWN;
    *characteristics = MFMEDIASOURCE_IS_LIVE;
    return S_OK;
}

static HRESULT WINAPI source_CreatePresentationDescriptor(IMFMediaSourceEx *iface, IMFPresentationDescriptor **out)
{
    struct camera_source *source = impl_from_IMFMediaSourceEx(iface);
    HRESULT hr;

    TRACE("%p, %p.\n", iface, out);

    if (source->state == SHUT_DOWN) return MF_E_SHUTDOWN;
    if (SUCCEEDED(hr = MFCreatePresentationDescriptor(1, &source->descriptor, out)))
        hr = IMFPresentationDescriptor_SelectStream(*out, 0);
    return hr;
}

static HRESULT WINAPI source_Start(IMFMediaSourceEx *iface, IMFPresentationDescriptor *pd, const GUID *time_format,
        const PROPVARIANT *position)
{
    struct camera_source *source = impl_from_IMFMediaSourceEx(iface);
    const struct camera_type *type;
    IMFStreamDescriptor *descriptor;
    IMFMediaTypeHandler *handler;
    IMFMediaType *media_type;
    BOOL selected = FALSE;
    PROPVARIANT time;
    ULONG interval;
    DWORD error;
    HRESULT hr;

    TRACE("%p, %p, %s, %p.\n", iface, pd, debugstr_guid(time_format), position);

    if (!pd || !position) return E_INVALIDARG;
    if (time_format && !IsEqualGUID(time_format, &GUID_NULL)) return MF_E_UNSUPPORTED_TIME_FORMAT;
    if (source->state == SHUT_DOWN) return MF_E_SHUTDOWN;

    if (FAILED(hr = IMFPresentationDescriptor_GetStreamDescriptorByIndex(pd, 0, &selected, &descriptor))) return hr;
    hr = IMFStreamDescriptor_GetMediaTypeHandler(descriptor, &handler);
    IMFStreamDescriptor_Release(descriptor);
    if (FAILED(hr)) return hr;
    if (FAILED(hr = IMFMediaTypeHandler_GetCurrentMediaType(handler, &media_type)))
    {
        IMFMediaTypeHandler_Release(handler);
        return hr;
    }

    stop_camera(source);

    EnterCriticalSection(&source->cs);
    source->handler = handler;
    source->media_type = media_type;
    type = find_type(source, media_type, &interval);
    if (!type) forget_type(source);
    LeaveCriticalSection(&source->cs);
    if (!type) return MF_E_INVALIDMEDIATYPE;

    if (selected)
    {
        if ((error = CamStart(source->client, type->format, interval)))
        {
            WARN("The camera doesn't start, error %lu.\n", error);
            return hr_from_camera_error(error);
        }
        source->current = type;
        source->quit = FALSE;
        source->clock_offset = MFGetSystemTime() - (LONGLONG)GetTickCount64() * 10000;
    }

    PropVariantInit(&time);
    time.vt = VT_I8;
    time.hVal.QuadPart = MFGetSystemTime();

    EnterCriticalSection(&source->cs);
    source->state = RUNNING;
    if (selected)
    {
        IMFMediaEventQueue_QueueEventParamUnk(source->source_events,
                source->seen ? MEUpdatedStream : MENewStream, &GUID_NULL, S_OK,
                (IUnknown *)&source->IMFMediaStream_iface);
        source->seen = TRUE;
    }
    IMFMediaEventQueue_QueueEventParamVar(source->source_events, MESourceStarted, &GUID_NULL, S_OK, &time);
    if (selected)
    {
        IMFMediaEventQueue_QueueEventParamVar(source->stream_events, MEStreamStarted, &GUID_NULL, S_OK, &time);
        if (!(source->thread = CreateThread(NULL, 0, camera_thread, source, 0, NULL)))
        {
            CamStop(source->client);
            hr = E_OUTOFMEMORY;
        }
        else SetThreadPriority(source->thread, THREAD_PRIORITY_ABOVE_NORMAL);
    }
    LeaveCriticalSection(&source->cs);
    return hr;
}

static HRESULT WINAPI source_Stop(IMFMediaSourceEx *iface)
{
    struct camera_source *source = impl_from_IMFMediaSourceEx(iface);
    BOOL running;

    TRACE("%p.\n", iface);

    if (source->state == SHUT_DOWN) return MF_E_SHUTDOWN;
    running = source->thread != NULL;
    stop_camera(source);
    source->state = STOPPED;

    if (running)
        IMFMediaEventQueue_QueueEventParamVar(source->stream_events, MEStreamStopped, &GUID_NULL, S_OK, NULL);
    return IMFMediaEventQueue_QueueEventParamVar(source->source_events, MESourceStopped, &GUID_NULL, S_OK, NULL);
}

static HRESULT WINAPI source_Pause(IMFMediaSourceEx *iface)
{
    if (impl_from_IMFMediaSourceEx(iface)->state == SHUT_DOWN) return MF_E_SHUTDOWN;
    return MF_E_INVALID_STATE_TRANSITION;   /* life has no pause button */
}

static HRESULT WINAPI source_Shutdown(IMFMediaSourceEx *iface)
{
    struct camera_source *source = impl_from_IMFMediaSourceEx(iface);

    TRACE("%p.\n", iface);

    if (source->state == SHUT_DOWN) return MF_E_SHUTDOWN;
    source->state = SHUT_DOWN;
    stop_camera(source);
    IMFMediaEventQueue_Shutdown(source->source_events);
    IMFMediaEventQueue_Shutdown(source->stream_events);
    return S_OK;
}

static HRESULT WINAPI source_GetSourceAttributes(IMFMediaSourceEx *iface, IMFAttributes **out)
{
    struct camera_source *source = impl_from_IMFMediaSourceEx(iface);

    if (source->state == SHUT_DOWN) return MF_E_SHUTDOWN;
    IMFAttributes_AddRef(*out = source->attributes);
    return S_OK;
}

static HRESULT WINAPI source_GetStreamAttributes(IMFMediaSourceEx *iface, DWORD stream, IMFAttributes **out)
{
    struct camera_source *source = impl_from_IMFMediaSourceEx(iface);

    if (source->state == SHUT_DOWN) return MF_E_SHUTDOWN;
    if (stream) return MF_E_INVALIDSTREAMNUMBER;
    IMFAttributes_AddRef(*out = source->stream_attributes);
    return S_OK;
}

static HRESULT WINAPI source_SetD3DManager(IMFMediaSourceEx *iface, IUnknown *manager)
{
    TRACE("%p, %p.\n", iface, manager);     /* our pictures live in plain memory */
    return S_OK;
}

static const IMFMediaSourceExVtbl source_vtbl =
{
    source_QueryInterface,
    source_AddRef,
    source_Release,
    source_GetEvent,
    source_BeginGetEvent,
    source_EndGetEvent,
    source_QueueEvent,
    source_GetCharacteristics,
    source_CreatePresentationDescriptor,
    source_Start,
    source_Stop,
    source_Pause,
    source_Shutdown,
    source_GetSourceAttributes,
    source_GetStreamAttributes,
    source_SetD3DManager,
};

/* Stream */

static HRESULT WINAPI stream_QueryInterface(IMFMediaStream *iface, REFIID riid, void **out)
{
    TRACE("%p, %s, %p.\n", iface, debugstr_guid(riid), out);

    if (IsEqualIID(riid, &IID_IMFMediaStream) || IsEqualIID(riid, &IID_IMFMediaEventGenerator)
            || IsEqualIID(riid, &IID_IUnknown))
    {
        *out = iface;
        IMFMediaStream_AddRef(iface);
        return S_OK;
    }
    WARN("%s, not found.\n", debugstr_guid(riid));
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI stream_AddRef(IMFMediaStream *iface)
{
    return IMFMediaSourceEx_AddRef(&impl_from_IMFMediaStream(iface)->IMFMediaSourceEx_iface);
}

static ULONG WINAPI stream_Release(IMFMediaStream *iface)
{
    return IMFMediaSourceEx_Release(&impl_from_IMFMediaStream(iface)->IMFMediaSourceEx_iface);
}

static HRESULT WINAPI stream_GetEvent(IMFMediaStream *iface, DWORD flags, IMFMediaEvent **event)
{
    return IMFMediaEventQueue_GetEvent(impl_from_IMFMediaStream(iface)->stream_events, flags, event);
}

static HRESULT WINAPI stream_BeginGetEvent(IMFMediaStream *iface, IMFAsyncCallback *callback, IUnknown *state)
{
    return IMFMediaEventQueue_BeginGetEvent(impl_from_IMFMediaStream(iface)->stream_events, callback, state);
}

static HRESULT WINAPI stream_EndGetEvent(IMFMediaStream *iface, IMFAsyncResult *result, IMFMediaEvent **event)
{
    return IMFMediaEventQueue_EndGetEvent(impl_from_IMFMediaStream(iface)->stream_events, result, event);
}

static HRESULT WINAPI stream_QueueEvent(IMFMediaStream *iface, MediaEventType type, REFGUID ext, HRESULT hr,
        const PROPVARIANT *value)
{
    return IMFMediaEventQueue_QueueEventParamVar(impl_from_IMFMediaStream(iface)->stream_events, type, ext, hr, value);
}

static HRESULT WINAPI stream_GetMediaSource(IMFMediaStream *iface, IMFMediaSource **out)
{
    struct camera_source *source = impl_from_IMFMediaStream(iface);

    if (source->state == SHUT_DOWN) return MF_E_SHUTDOWN;
    *out = (IMFMediaSource *)&source->IMFMediaSourceEx_iface;
    IMFMediaSource_AddRef(*out);
    return S_OK;
}

static HRESULT WINAPI stream_GetStreamDescriptor(IMFMediaStream *iface, IMFStreamDescriptor **out)
{
    struct camera_source *source = impl_from_IMFMediaStream(iface);

    if (source->state == SHUT_DOWN) return MF_E_SHUTDOWN;
    IMFStreamDescriptor_AddRef(*out = source->descriptor);
    return S_OK;
}

static HRESULT WINAPI stream_RequestSample(IMFMediaStream *iface, IUnknown *token)
{
    struct camera_source *source = impl_from_IMFMediaStream(iface);
    HRESULT hr = S_OK;

    EnterCriticalSection(&source->cs);
    if (source->state == SHUT_DOWN) hr = MF_E_SHUTDOWN;
    else if (source->state != RUNNING) hr = MF_E_MEDIA_SOURCE_WRONGSTATE;
    else if (source->token_count == MAX_TOKENS) hr = MF_E_NOTACCEPTING;
    else
    {
        if (token) IUnknown_AddRef(token);
        source->tokens[source->token_count++] = token;
        look_for_new_type(source);
    }
    LeaveCriticalSection(&source->cs);
    return hr;
}

static const IMFMediaStreamVtbl stream_vtbl =
{
    stream_QueryInterface,
    stream_AddRef,
    stream_Release,
    stream_GetEvent,
    stream_BeginGetEvent,
    stream_EndGetEvent,
    stream_QueueEvent,
    stream_GetMediaSource,
    stream_GetStreamDescriptor,
    stream_RequestSample,
};

/* Services and picture settings: other faces of the source */

#define FACE(type, name) \
static struct camera_source *impl_from_ ## type(type *iface) \
{ \
    return CONTAINING_RECORD(iface, struct camera_source, type ## _iface); \
} \
static HRESULT WINAPI name ## _QueryInterface(type *iface, REFIID riid, void **out) \
{ \
    return IMFMediaSourceEx_QueryInterface(&impl_from_ ## type(iface)->IMFMediaSourceEx_iface, riid, out); \
} \
static ULONG WINAPI name ## _AddRef(type *iface) \
{ \
    return IMFMediaSourceEx_AddRef(&impl_from_ ## type(iface)->IMFMediaSourceEx_iface); \
} \
static ULONG WINAPI name ## _Release(type *iface) \
{ \
    return IMFMediaSourceEx_Release(&impl_from_ ## type(iface)->IMFMediaSourceEx_iface); \
}

FACE(IMFGetService, service)
FACE(IAMVideoProcAmp, proc_amp)
FACE(IAMCameraControl, control)

static HRESULT WINAPI service_GetService(IMFGetService *iface, REFGUID service, REFIID riid, void **out)
{
    TRACE("%p, %s, %s, %p.\n", iface, debugstr_guid(service), debugstr_guid(riid), out);

    if (IsEqualGUID(service, &MF_MEDIASOURCE_SERVICE)
            || IsEqualGUID(service, &GUID_NULL))
        return IMFGetService_QueryInterface(iface, riid, out);
    *out = NULL;
    return MF_E_UNSUPPORTED_SERVICE;
}

static const IMFGetServiceVtbl service_vtbl =
{
    service_QueryInterface,
    service_AddRef,
    service_Release,
    service_GetService,
};

static HRESULT get_range(struct camera_source *source, ULONG number, LONG *min, LONG *max, LONG *step,
        LONG *def, LONG *flags)
{
    PAWCAM_PROPERTY property;
    DWORD error;

    if ((error = CamGetProperty(source->client, number, &property))) return hr_from_camera_error(error);
    *min = property.Minimum;
    *max = property.Maximum;
    *step = property.Step;
    *def = property.Default;
    *flags = property.Capabilities;
    return S_OK;
}

static HRESULT get_property(struct camera_source *source, ULONG number, LONG *value, LONG *flags)
{
    PAWCAM_PROPERTY property;
    DWORD error;

    if ((error = CamGetProperty(source->client, number, &property))) return hr_from_camera_error(error);
    *value = property.Value;
    *flags = property.Flags;
    return S_OK;
}

static HRESULT WINAPI proc_amp_GetRange(IAMVideoProcAmp *iface, LONG property, LONG *min, LONG *max, LONG *step,
        LONG *def, LONG *flags)
{
    return get_range(impl_from_IAMVideoProcAmp(iface), property, min, max, step, def, flags);
}

static HRESULT WINAPI proc_amp_Set(IAMVideoProcAmp *iface, LONG property, LONG value, LONG flags)
{
    return hr_from_camera_error(CamSetProperty(impl_from_IAMVideoProcAmp(iface)->client, property, value, flags));
}

static HRESULT WINAPI proc_amp_Get(IAMVideoProcAmp *iface, LONG property, LONG *value, LONG *flags)
{
    return get_property(impl_from_IAMVideoProcAmp(iface), property, value, flags);
}

static const IAMVideoProcAmpVtbl proc_amp_vtbl =
{
    proc_amp_QueryInterface,
    proc_amp_AddRef,
    proc_amp_Release,
    proc_amp_GetRange,
    proc_amp_Set,
    proc_amp_Get,
};

/* Zoom, exposure and focus have their own numbers, ours start at 0x100 */
static HRESULT WINAPI control_GetRange(IAMCameraControl *iface, LONG property, LONG *min, LONG *max, LONG *step,
        LONG *def, LONG *flags)
{
    return get_range(impl_from_IAMCameraControl(iface), 0x100 + property, min, max, step, def, flags);
}

static HRESULT WINAPI control_Set(IAMCameraControl *iface, LONG property, LONG value, LONG flags)
{
    return hr_from_camera_error(CamSetProperty(impl_from_IAMCameraControl(iface)->client,
            0x100 + property, value, flags));
}

static HRESULT WINAPI control_Get(IAMCameraControl *iface, LONG property, LONG *value, LONG *flags)
{
    return get_property(impl_from_IAMCameraControl(iface), 0x100 + property, value, flags);
}

static const IAMCameraControlVtbl control_vtbl =
{
    control_QueryInterface,
    control_AddRef,
    control_Release,
    control_GetRange,
    control_Set,
    control_Get,
};

/* Finding and opening */

static HRESULT create_camera_source(IMFAttributes *attributes, IMFMediaSource **out)
{
    struct camera_source *source;
    WCHAR *path = NULL, first[MAX_PATH];
    UINT32 length;
    DWORD error;
    HRESULT hr;

    if (FAILED(IMFAttributes_GetAllocatedString(attributes,
            &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, &path, &length)))
    {
        if (!CamEnum(0, first, ARRAY_SIZE(first), NULL, 0)) return MF_E_NO_CAPTURE_DEVICES_AVAILABLE;
    }

    if (!(source = calloc(1, sizeof(*source))))
    {
        CoTaskMemFree(path);
        return E_OUTOFMEMORY;
    }
    source->IMFMediaSourceEx_iface.lpVtbl = &source_vtbl;
    source->IMFMediaStream_iface.lpVtbl = &stream_vtbl;
    source->IMFGetService_iface.lpVtbl = &service_vtbl;
    source->IAMVideoProcAmp_iface.lpVtbl = &proc_amp_vtbl;
    source->IAMCameraControl_iface.lpVtbl = &control_vtbl;
    source->refcount = 1;
    InitializeCriticalSection(&source->cs);

    if ((error = CamOpen(path ? path : first, &source->client)))
    {
        WARN("Can't open %s, error %lu.\n", debugstr_w(path ? path : first), error);
        source->client = NULL;
        hr = hr_from_camera_error(error);
    }
    else hr = MFCreateEventQueue(&source->source_events);
    CoTaskMemFree(path);

    if (SUCCEEDED(hr)) hr = MFCreateEventQueue(&source->stream_events);
    if (SUCCEEDED(hr)) hr = MFCreateAttributes(&source->attributes, 4);
    if (SUCCEEDED(hr)) hr = IMFAttributes_CopyAllItems(attributes, source->attributes);
    if (SUCCEEDED(hr)) hr = MFCreateAttributes(&source->stream_attributes, 3);
    if (SUCCEEDED(hr))
    {
        IMFAttributes_SetUINT32(source->stream_attributes, &MF_DEVICESTREAM_STREAM_ID, 0);
        IMFAttributes_SetGUID(source->stream_attributes, &MF_DEVICESTREAM_STREAM_CATEGORY, &PINNAME_VIDEO_CAPTURE);
        IMFAttributes_SetUINT32(source->stream_attributes, &MF_DEVICESTREAM_FRAMESERVER_SHARED, FALSE);
        hr = create_types(source);
    }
    if (SUCCEEDED(hr))
        IMFStreamDescriptor_SetGUID(source->descriptor, &MF_DEVICESTREAM_STREAM_CATEGORY, &PINNAME_VIDEO_CAPTURE);

    if (FAILED(hr))
    {
        IMFMediaSourceEx_Release(&source->IMFMediaSourceEx_iface);
        return hr;
    }

    *out = (IMFMediaSource *)&source->IMFMediaSourceEx_iface;
    return S_OK;
}

static HRESULT video_capture_create_object(IMFAttributes *attributes, void *context, IUnknown **object)
{
    return create_camera_source(attributes, (IMFMediaSource **)object);
}

static void video_capture_shutdown_object(void *context, IUnknown *object)
{
    IMFMediaSource *source;

    if (SUCCEEDED(IUnknown_QueryInterface(object, &IID_IMFMediaSource, (void **)&source)))
    {
        IMFMediaSource_Shutdown(source);
        IMFMediaSource_Release(source);
    }
}

static void video_capture_free_private(void *context)
{
}

static const struct activate_funcs video_capture_activate_funcs =
{
    video_capture_create_object,
    video_capture_shutdown_object,
    video_capture_free_private,
};

HRESULT enum_video_capture_sources(IMFAttributes *attributes, IMFActivate ***sources, UINT32 *ret_count)
{
    WCHAR path[MAX_PATH], name[128];
    IMFActivate **list, *activate;
    UINT count = 0, i;
    HRESULT hr = S_OK;

    *sources = NULL;
    *ret_count = 0;

    while (CamEnum(count, NULL, 0, NULL, 0)) count++;
    if (!count) return S_OK;
    if (!(list = CoTaskMemAlloc(count * sizeof(*list)))) return E_OUTOFMEMORY;

    for (i = 0; i < count && CamEnum(i, path, ARRAY_SIZE(path), name, ARRAY_SIZE(name)); i++)
    {
        if (FAILED(hr = create_activation_object(NULL, &video_capture_activate_funcs, &activate))) break;
        list[(*ret_count)++] = activate;
        IMFActivate_SetGUID(activate, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
        IMFActivate_SetGUID(activate, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_CATEGORY, &KSCATEGORY_VIDEO_CAMERA);
        IMFActivate_SetUINT32(activate, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_HW_SOURCE, TRUE);
        IMFActivate_SetString(activate, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, path);
        IMFActivate_SetString(activate, &MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, name);
    }

    if (FAILED(hr) || !*ret_count)
    {
        for (i = 0; i < *ret_count; i++) IMFActivate_Release(list[i]);
        CoTaskMemFree(list);
        *ret_count = 0;
        return hr;
    }

    *sources = list;
    return S_OK;
}

/* The camera itself is looked for when the program activates the object, not here */
HRESULT create_video_capture_activate(IMFAttributes *attributes, IMFActivate **ret)
{
    IMFActivate *activate;
    UINT32 length;
    HRESULT hr;

    /* Required, so that a program can't get another camera than it meant */
    if (FAILED(hr = IMFAttributes_GetStringLength(attributes,
            &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, &length)))
        return hr;

    if (FAILED(hr = create_activation_object(NULL, &video_capture_activate_funcs, &activate))) return hr;
    if (FAILED(hr = IMFAttributes_CopyAllItems(attributes, (IMFAttributes *)activate)))
    {
        IMFActivate_Release(activate);
        return hr;
    }

    *ret = activate;
    return S_OK;
}

HRESULT create_video_capture_source(IMFAttributes *attributes, IMFMediaSource **source)
{
    return create_camera_source(attributes, source);
}
