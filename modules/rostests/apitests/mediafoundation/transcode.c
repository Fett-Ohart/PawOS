/*
 * PROJECT:     PawOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for MFCreateTranscodeProfile and MFCreateTranscodeTopology
 *
 * PawOS has neither encoders nor media sinks, so this brings its own: a source with a picture stream and a sound
 * stream, "encoders" that pass everything on, and a "MP4 writer" that puts the samples into the file one after the
 * other. The writer takes the place of the real one through a class ID that only Wine and PawOS use.
 */

#define COBJMACROS

#include <stdarg.h>
#include "windef.h"
#include "winbase.h"
#include "initguid.h"
#include "mfapi.h"
#include "mfidl.h"
#include "mferror.h"
#include "mftransform.h"
#include "cguid.h"
#include "wine/mfinternal.h"

#include "wine/test.h"

#define RATIO(a, b) ((UINT64)(a) << 32 | (b))
#define SAMPLE_COUNT 5
#define SAMPLE_SIZE 16

enum { AUDIO, VIDEO };
static const GUID *const majors[] = { &MFMediaType_Audio, &MFMediaType_Video };

static IMFMediaType *create_raw_type(unsigned int which)
{
    IMFMediaType *type;
    HRESULT hr;

    hr = MFCreateMediaType(&type);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    IMFMediaType_SetGUID(type, &MF_MT_MAJOR_TYPE, majors[which]);
    if (which == VIDEO)
    {
        IMFMediaType_SetGUID(type, &MF_MT_SUBTYPE, &MFVideoFormat_YUY2);
        IMFMediaType_SetUINT64(type, &MF_MT_FRAME_SIZE, RATIO(320, 240));
        IMFMediaType_SetUINT64(type, &MF_MT_FRAME_RATE, RATIO(25, 1));
    }
    else
    {
        IMFMediaType_SetGUID(type, &MF_MT_SUBTYPE, &MFAudioFormat_PCM);
        IMFMediaType_SetUINT32(type, &MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
        IMFMediaType_SetUINT32(type, &MF_MT_AUDIO_NUM_CHANNELS, 2);
        IMFMediaType_SetUINT32(type, &MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        IMFMediaType_SetUINT32(type, &MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
        IMFMediaType_SetUINT32(type, &MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 192000);
    }
    return type;
}

/* All objects below are static, nobody counts their references */
#define NO_REFERENCES(prefix, iface_type) \
    static ULONG WINAPI prefix ## _AddRef(iface_type *iface) { return 2; } \
    static ULONG WINAPI prefix ## _Release(iface_type *iface) { return 1; }

#define EVENTS(prefix, iface_type, queue) \
    static HRESULT WINAPI prefix ## _GetEvent(iface_type *iface, DWORD flags, IMFMediaEvent **event) \
    { return IMFMediaEventQueue_GetEvent(queue, flags, event); } \
    static HRESULT WINAPI prefix ## _BeginGetEvent(iface_type *iface, IMFAsyncCallback *callback, IUnknown *state) \
    { return IMFMediaEventQueue_BeginGetEvent(queue, callback, state); } \
    static HRESULT WINAPI prefix ## _EndGetEvent(iface_type *iface, IMFAsyncResult *result, IMFMediaEvent **event) \
    { return IMFMediaEventQueue_EndGetEvent(queue, result, event); } \
    static HRESULT WINAPI prefix ## _QueueEvent(iface_type *iface, MediaEventType type, REFGUID guid, HRESULT status, \
            const PROPVARIANT *value) \
    { return IMFMediaEventQueue_QueueEventParamVar(queue, type, guid, status, value); }

/* Source */

struct stream
{
    IMFMediaStream IMFMediaStream_iface;
    IMFMediaEventQueue *queue;
    IMFStreamDescriptor *sd;
    BOOL active, announced;
    unsigned int sent;
};

static struct
{
    IMFMediaSource IMFMediaSource_iface;
    IMFMediaEventQueue *queue;
    struct stream streams[2];
    unsigned int running;
    UINT32 selected;
} source;

static struct stream *impl_from_IMFMediaStream(IMFMediaStream *iface)
{
    return CONTAINING_RECORD(iface, struct stream, IMFMediaStream_iface);
}

static HRESULT WINAPI stream_QueryInterface(IMFMediaStream *iface, REFIID riid, void **out)
{
    BOOL match = IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IMFMediaEventGenerator)
            || IsEqualIID(riid, &IID_IMFMediaStream);
    *out = match ? iface : NULL;
    return match ? S_OK : E_NOINTERFACE;
}
NO_REFERENCES(stream, IMFMediaStream)
EVENTS(stream, IMFMediaStream, impl_from_IMFMediaStream(iface)->queue)

static HRESULT WINAPI stream_GetMediaSource(IMFMediaStream *iface, IMFMediaSource **out)
{
    *out = &source.IMFMediaSource_iface;
    return S_OK;
}

static HRESULT WINAPI stream_GetStreamDescriptor(IMFMediaStream *iface, IMFStreamDescriptor **sd)
{
    IMFStreamDescriptor_AddRef(*sd = impl_from_IMFMediaStream(iface)->sd);
    return S_OK;
}

static HRESULT WINAPI stream_RequestSample(IMFMediaStream *iface, IUnknown *token)
{
    struct stream *stream = impl_from_IMFMediaStream(iface);
    IMFMediaBuffer *buffer;
    IMFSample *sample;
    BYTE *data;

    if (stream->sent > SAMPLE_COUNT)
        return MF_E_END_OF_STREAM;
    /* Like Wine's own sources, answer the request after the last sample with the end of the stream.
     * The session (Wine's code) only passes the end on to a sink that is still waiting for a sample. */
    if (stream->sent == SAMPLE_COUNT)
    {
        ++stream->sent;
        IMFMediaEventQueue_QueueEventParamVar(stream->queue, MEEndOfStream, &GUID_NULL, S_OK, NULL);
        if (!InterlockedDecrement((LONG *)&source.running))
            IMFMediaEventQueue_QueueEventParamVar(source.queue, MEEndOfPresentation, &GUID_NULL, S_OK, NULL);
        return S_OK;
    }

    MFCreateMemoryBuffer(SAMPLE_SIZE, &buffer);
    IMFMediaBuffer_Lock(buffer, &data, NULL, NULL);
    memset(data, stream == &source.streams[VIDEO] ? 'V' : 'A', SAMPLE_SIZE);
    IMFMediaBuffer_Unlock(buffer);
    IMFMediaBuffer_SetCurrentLength(buffer, SAMPLE_SIZE);
    MFCreateSample(&sample);
    IMFSample_AddBuffer(sample, buffer);
    IMFMediaBuffer_Release(buffer);
    IMFSample_SetSampleTime(sample, stream->sent * 400000);
    IMFSample_SetSampleDuration(sample, 400000);
    if (token) IMFSample_SetUnknown(sample, &MFSampleExtension_Token, token);
    IMFMediaEventQueue_QueueEventParamUnk(stream->queue, MEMediaSample, &GUID_NULL, S_OK, (IUnknown *)sample);
    IMFSample_Release(sample);

    ++stream->sent;
    return S_OK;
}

static const IMFMediaStreamVtbl stream_vtbl =
{
    stream_QueryInterface, stream_AddRef, stream_Release, stream_GetEvent, stream_BeginGetEvent, stream_EndGetEvent,
    stream_QueueEvent, stream_GetMediaSource, stream_GetStreamDescriptor, stream_RequestSample,
};

static HRESULT WINAPI source_QueryInterface(IMFMediaSource *iface, REFIID riid, void **out)
{
    BOOL match = IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IMFMediaEventGenerator)
            || IsEqualIID(riid, &IID_IMFMediaSource);
    *out = match ? iface : NULL;
    return match ? S_OK : E_NOINTERFACE;
}
NO_REFERENCES(source, IMFMediaSource)
EVENTS(source, IMFMediaSource, source.queue)

static HRESULT WINAPI source_GetCharacteristics(IMFMediaSource *iface, DWORD *flags)
{
    *flags = 0;
    return S_OK;
}

static HRESULT WINAPI source_CreatePresentationDescriptor(IMFMediaSource *iface, IMFPresentationDescriptor **pd)
{
    IMFStreamDescriptor *sds[] = { source.streams[0].sd, source.streams[1].sd };
    unsigned int i;
    HRESULT hr;

    if (FAILED(hr = MFCreatePresentationDescriptor(ARRAY_SIZE(sds), sds, pd))) return hr;
    for (i = 0; i < ARRAY_SIZE(sds); ++i)
    {
        if (source.selected & (1 << i)) IMFPresentationDescriptor_SelectStream(*pd, i);
        else IMFPresentationDescriptor_DeselectStream(*pd, i);
    }
    return S_OK;
}

static HRESULT WINAPI source_Start(IMFMediaSource *iface, IMFPresentationDescriptor *pd, const GUID *format,
        const PROPVARIANT *position)
{
    IMFStreamDescriptor *sd;
    PROPVARIANT zero;
    unsigned int i;
    BOOL selected;

    zero.vt = VT_I8;
    zero.hVal.QuadPart = 0;
    source.running = 0;
    for (i = 0; i < ARRAY_SIZE(source.streams); ++i)
    {
        IMFPresentationDescriptor_GetStreamDescriptorByIndex(pd, i, &selected, &sd);
        IMFStreamDescriptor_Release(sd);
        source.streams[i].active = selected;
        source.streams[i].sent = 0;
        source.running += selected;
    }
    for (i = 0; i < ARRAY_SIZE(source.streams); ++i)
    {
        if (source.streams[i].active)
            IMFMediaEventQueue_QueueEventParamUnk(source.queue, MENewStream, &GUID_NULL, S_OK,
                    (IUnknown *)&source.streams[i].IMFMediaStream_iface);
    }
    IMFMediaEventQueue_QueueEventParamVar(source.queue, MESourceStarted, &GUID_NULL, S_OK, &zero);
    for (i = 0; i < ARRAY_SIZE(source.streams); ++i)
    {
        if (source.streams[i].active)
            IMFMediaEventQueue_QueueEventParamVar(source.streams[i].queue, MEStreamStarted, &GUID_NULL, S_OK, &zero);
    }
    return S_OK;
}

static HRESULT WINAPI source_Stop(IMFMediaSource *iface)
{
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(source.streams); ++i)
    {
        if (source.streams[i].active)
            IMFMediaEventQueue_QueueEventParamVar(source.streams[i].queue, MEStreamStopped, &GUID_NULL, S_OK, NULL);
    }
    return IMFMediaEventQueue_QueueEventParamVar(source.queue, MESourceStopped, &GUID_NULL, S_OK, NULL);
}

static HRESULT WINAPI source_Pause(IMFMediaSource *iface) { return E_NOTIMPL; }
static HRESULT WINAPI source_Shutdown(IMFMediaSource *iface) { return S_OK; }

static const IMFMediaSourceVtbl source_vtbl =
{
    source_QueryInterface, source_AddRef, source_Release, source_GetEvent, source_BeginGetEvent, source_EndGetEvent,
    source_QueueEvent, source_GetCharacteristics, source_CreatePresentationDescriptor, source_Start, source_Stop,
    source_Pause, source_Shutdown,
};

static void init_source(void)
{
    IMFMediaTypeHandler *handler;
    IMFMediaType *type;
    unsigned int i;
    HRESULT hr;

    source.IMFMediaSource_iface.lpVtbl = &source_vtbl;
    source.selected = ~0u;
    MFCreateEventQueue(&source.queue);
    for (i = 0; i < ARRAY_SIZE(source.streams); ++i)
    {
        source.streams[i].IMFMediaStream_iface.lpVtbl = &stream_vtbl;
        MFCreateEventQueue(&source.streams[i].queue);
        type = create_raw_type(i);
        hr = MFCreateStreamDescriptor(i + 1, 1, &type, &source.streams[i].sd);
        ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
        hr = IMFStreamDescriptor_GetMediaTypeHandler(source.streams[i].sd, &handler);
        ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
        hr = IMFMediaTypeHandler_SetCurrentMediaType(handler, type);
        ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
        IMFMediaTypeHandler_Release(handler);
        IMFMediaType_Release(type);
    }
}

/* A session leaves its subscription behind */
static void reset_source_events(void)
{
    unsigned int i;

    IMFMediaEventQueue_Shutdown(source.queue);
    IMFMediaEventQueue_Release(source.queue);
    MFCreateEventQueue(&source.queue);
    for (i = 0; i < ARRAY_SIZE(source.streams); ++i)
    {
        IMFMediaEventQueue_Shutdown(source.streams[i].queue);
        IMFMediaEventQueue_Release(source.streams[i].queue);
        MFCreateEventQueue(&source.streams[i].queue);
    }
}

/* Encoders */

struct encoder
{
    IMFTransform IMFTransform_iface;
    IClassFactory IClassFactory_iface;
    IMFMediaType *input, *output;
    IMFSample *sample;
    unsigned int encoded;
} encoders[2];

static const BYTE codec_data[] = {1, 2, 3};

static struct encoder *impl_from_IMFTransform(IMFTransform *iface)
{
    return CONTAINING_RECORD(iface, struct encoder, IMFTransform_iface);
}

static unsigned int encoder_index(struct encoder *encoder)
{
    return encoder - encoders;
}

static HRESULT WINAPI encoder_QueryInterface(IMFTransform *iface, REFIID riid, void **out)
{
    BOOL match = IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IMFTransform);
    *out = match ? iface : NULL;
    return match ? S_OK : E_NOINTERFACE;
}
NO_REFERENCES(encoder, IMFTransform)

static HRESULT WINAPI encoder_GetStreamLimits(IMFTransform *iface, DWORD *input_min, DWORD *input_max, DWORD *output_min,
        DWORD *output_max)
{
    *input_min = *input_max = *output_min = *output_max = 1;
    return S_OK;
}
static HRESULT WINAPI encoder_GetStreamCount(IMFTransform *iface, DWORD *inputs, DWORD *outputs)
{
    *inputs = *outputs = 1;
    return S_OK;
}
static HRESULT WINAPI encoder_GetStreamIDs(IMFTransform *iface, DWORD input_size, DWORD *inputs, DWORD output_size,
        DWORD *outputs) { return E_NOTIMPL; }
static HRESULT WINAPI encoder_GetInputStreamInfo(IMFTransform *iface, DWORD id, MFT_INPUT_STREAM_INFO *info)
{
    memset(info, 0, sizeof(*info));
    return S_OK;
}
static HRESULT WINAPI encoder_GetOutputStreamInfo(IMFTransform *iface, DWORD id, MFT_OUTPUT_STREAM_INFO *info)
{
    memset(info, 0, sizeof(*info));
    info->dwFlags = MFT_OUTPUT_STREAM_PROVIDES_SAMPLES;
    return S_OK;
}
static HRESULT WINAPI encoder_GetAttributes(IMFTransform *iface, IMFAttributes **attributes) { return E_NOTIMPL; }
static HRESULT WINAPI encoder_GetStreamAttributes(IMFTransform *iface, DWORD id, IMFAttributes **attributes) { return E_NOTIMPL; }
static HRESULT WINAPI encoder_DeleteInputStream(IMFTransform *iface, DWORD id) { return E_NOTIMPL; }
static HRESULT WINAPI encoder_AddInputStreams(IMFTransform *iface, DWORD count, DWORD *ids) { return E_NOTIMPL; }

static HRESULT WINAPI encoder_GetInputAvailableType(IMFTransform *iface, DWORD id, DWORD index, IMFMediaType **type)
{
    if (index) return MF_E_NO_MORE_TYPES;
    *type = create_raw_type(encoder_index(impl_from_IMFTransform(iface)));
    return S_OK;
}

static HRESULT WINAPI encoder_GetOutputAvailableType(IMFTransform *iface, DWORD id, DWORD index, IMFMediaType **type)
{
    unsigned int which = encoder_index(impl_from_IMFTransform(iface));

    /* The sound encoder has two rates to choose from */
    if (which == VIDEO || index > 1) return MF_E_NO_MORE_TYPES;
    MFCreateMediaType(type);
    IMFMediaType_SetGUID(*type, &MF_MT_MAJOR_TYPE, &MFMediaType_Audio);
    IMFMediaType_SetGUID(*type, &MF_MT_SUBTYPE, &MFAudioFormat_AAC);
    IMFMediaType_SetUINT32(*type, &MF_MT_AUDIO_SAMPLES_PER_SECOND, index ? 48000 : 44100);
    IMFMediaType_SetUINT32(*type, &MF_MT_AUDIO_NUM_CHANNELS, 2);
    IMFMediaType_SetBlob(*type, &MF_MT_USER_DATA, codec_data, sizeof(codec_data));
    return S_OK;
}

static HRESULT set_type(IMFMediaType **dst, IMFMediaType *type, const GUID *expected, DWORD flags)
{
    GUID subtype;

    if (type && (FAILED(IMFMediaType_GetGUID(type, &MF_MT_SUBTYPE, &subtype)) || !IsEqualGUID(&subtype, expected)))
        return MF_E_INVALIDMEDIATYPE;
    if (flags & MFT_SET_TYPE_TEST_ONLY) return S_OK;
    if (*dst) IMFMediaType_Release(*dst);
    if ((*dst = type)) IMFMediaType_AddRef(type);
    return S_OK;
}

static HRESULT WINAPI encoder_SetInputType(IMFTransform *iface, DWORD id, IMFMediaType *type, DWORD flags)
{
    struct encoder *encoder = impl_from_IMFTransform(iface);

    return set_type(&encoder->input, type, encoder_index(encoder) == VIDEO ? &MFVideoFormat_YUY2 : &MFAudioFormat_PCM, flags);
}

static HRESULT WINAPI encoder_SetOutputType(IMFTransform *iface, DWORD id, IMFMediaType *type, DWORD flags)
{
    struct encoder *encoder = impl_from_IMFTransform(iface);
    unsigned int which = encoder_index(encoder);

    /* Insists on something that is only in the types it offers */
    if (type && which == AUDIO && FAILED(IMFMediaType_GetItem(type, &MF_MT_USER_DATA, NULL)))
        return MF_E_INVALIDMEDIATYPE;
    return set_type(&encoder->output, type, which == VIDEO ? &MFVideoFormat_H264 : &MFAudioFormat_AAC, flags);
}

static HRESULT get_type(IMFMediaType *src, IMFMediaType **type)
{
    if (!(*type = src)) return MF_E_TRANSFORM_TYPE_NOT_SET;
    IMFMediaType_AddRef(src);
    return S_OK;
}
static HRESULT WINAPI encoder_GetInputCurrentType(IMFTransform *iface, DWORD id, IMFMediaType **type)
{
    return get_type(impl_from_IMFTransform(iface)->input, type);
}
static HRESULT WINAPI encoder_GetOutputCurrentType(IMFTransform *iface, DWORD id, IMFMediaType **type)
{
    return get_type(impl_from_IMFTransform(iface)->output, type);
}
static HRESULT WINAPI encoder_GetInputStatus(IMFTransform *iface, DWORD id, DWORD *flags)
{
    *flags = impl_from_IMFTransform(iface)->sample ? 0 : MFT_INPUT_STATUS_ACCEPT_DATA;
    return S_OK;
}
static HRESULT WINAPI encoder_GetOutputStatus(IMFTransform *iface, DWORD *flags)
{
    *flags = impl_from_IMFTransform(iface)->sample ? MFT_OUTPUT_STATUS_SAMPLE_READY : 0;
    return S_OK;
}
static HRESULT WINAPI encoder_SetOutputBounds(IMFTransform *iface, LONGLONG lower, LONGLONG upper) { return E_NOTIMPL; }
static HRESULT WINAPI encoder_ProcessEvent(IMFTransform *iface, DWORD id, IMFMediaEvent *event) { return E_NOTIMPL; }
static HRESULT WINAPI encoder_ProcessMessage(IMFTransform *iface, MFT_MESSAGE_TYPE message, ULONG_PTR param) { return S_OK; }

static HRESULT WINAPI encoder_ProcessInput(IMFTransform *iface, DWORD id, IMFSample *sample, DWORD flags)
{
    struct encoder *encoder = impl_from_IMFTransform(iface);

    if (encoder->sample) return MF_E_NOTACCEPTING;
    IMFSample_AddRef(encoder->sample = sample);
    return S_OK;
}

static HRESULT WINAPI encoder_ProcessOutput(IMFTransform *iface, DWORD flags, DWORD count, MFT_OUTPUT_DATA_BUFFER *samples,
        DWORD *status)
{
    struct encoder *encoder = impl_from_IMFTransform(iface);

    if (!encoder->sample) return MF_E_TRANSFORM_NEED_MORE_INPUT;
    samples->pSample = encoder->sample;
    encoder->sample = NULL;
    encoder->encoded++;
    *status = 0;
    return S_OK;
}

static const IMFTransformVtbl encoder_vtbl =
{
    encoder_QueryInterface, encoder_AddRef, encoder_Release, encoder_GetStreamLimits, encoder_GetStreamCount,
    encoder_GetStreamIDs, encoder_GetInputStreamInfo, encoder_GetOutputStreamInfo, encoder_GetAttributes,
    encoder_GetStreamAttributes, encoder_GetStreamAttributes, encoder_DeleteInputStream, encoder_AddInputStreams,
    encoder_GetInputAvailableType, encoder_GetOutputAvailableType, encoder_SetInputType, encoder_SetOutputType,
    encoder_GetInputCurrentType, encoder_GetOutputCurrentType, encoder_GetInputStatus, encoder_GetOutputStatus,
    encoder_SetOutputBounds, encoder_ProcessEvent, encoder_ProcessMessage, encoder_ProcessInput, encoder_ProcessOutput,
};

static HRESULT WINAPI factory_QueryInterface(IClassFactory *iface, REFIID riid, void **out)
{
    BOOL match = IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IClassFactory);
    *out = match ? iface : NULL;
    return match ? S_OK : E_NOINTERFACE;
}
NO_REFERENCES(factory, IClassFactory)

static HRESULT WINAPI encoder_factory_CreateInstance(IClassFactory *iface, IUnknown *outer, REFIID riid, void **out)
{
    struct encoder *encoder = CONTAINING_RECORD(iface, struct encoder, IClassFactory_iface);
    return IMFTransform_QueryInterface(&encoder->IMFTransform_iface, riid, out);
}
static HRESULT WINAPI factory_LockServer(IClassFactory *iface, BOOL lock) { return S_OK; }

static const IClassFactoryVtbl encoder_factory_vtbl =
{
    factory_QueryInterface, factory_AddRef, factory_Release, encoder_factory_CreateInstance, factory_LockServer,
};

static void register_encoders(void)
{
    MFT_REGISTER_TYPE_INFO input = {MFMediaType_Video, MFVideoFormat_YUY2}, output = {MFMediaType_Video, MFVideoFormat_H264};
    unsigned int i;
    HRESULT hr;

    for (i = 0; i < ARRAY_SIZE(encoders); ++i)
    {
        encoders[i].IMFTransform_iface.lpVtbl = &encoder_vtbl;
        encoders[i].IClassFactory_iface.lpVtbl = &encoder_factory_vtbl;
    }
    hr = MFTRegisterLocal(&encoders[VIDEO].IClassFactory_iface, &MFT_CATEGORY_VIDEO_ENCODER, L"Test picture encoder", 0,
            1, &input, 1, &output);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    input.guidMajorType = output.guidMajorType = MFMediaType_Audio;
    input.guidSubtype = MFAudioFormat_PCM;
    output.guidSubtype = MFAudioFormat_AAC;
    hr = MFTRegisterLocal(&encoders[AUDIO].IClassFactory_iface, &MFT_CATEGORY_AUDIO_ENCODER, L"Test sound encoder", 0,
            1, &input, 1, &output);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
}

/* Writer */

struct stream_sink
{
    IMFStreamSink IMFStreamSink_iface;
    IMFMediaEventQueue *queue;
    IMFMediaTypeHandler *handler;
    unsigned int received;
    unsigned int markers;
};

static struct
{
    IMFMediaSink IMFMediaSink_iface;
    IMFClockStateSink IMFClockStateSink_iface;
    struct stream_sink streams[2];
    struct stream_sink *list[2];
    unsigned int count;
    IMFByteStream *file;
    IMFPresentationClock *clock;
    BOOL shut_down;
} sink;

static CRITICAL_SECTION marker_cs;
static BOOL hold_markers;

static struct stream_sink *impl_from_IMFStreamSink(IMFStreamSink *iface)
{
    return CONTAINING_RECORD(iface, struct stream_sink, IMFStreamSink_iface);
}

static HRESULT WINAPI stream_sink_QueryInterface(IMFStreamSink *iface, REFIID riid, void **out)
{
    BOOL match = IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IMFMediaEventGenerator)
            || IsEqualIID(riid, &IID_IMFStreamSink);
    *out = match ? iface : NULL;
    return match ? S_OK : E_NOINTERFACE;
}
NO_REFERENCES(stream_sink, IMFStreamSink)
EVENTS(stream_sink, IMFStreamSink, impl_from_IMFStreamSink(iface)->queue)

static HRESULT WINAPI stream_sink_GetMediaSink(IMFStreamSink *iface, IMFMediaSink **out)
{
    *out = &sink.IMFMediaSink_iface;
    return S_OK;
}
static HRESULT WINAPI stream_sink_GetIdentifier(IMFStreamSink *iface, DWORD *id)
{
    *id = impl_from_IMFStreamSink(iface) - sink.streams;
    return S_OK;
}
static HRESULT WINAPI stream_sink_GetMediaTypeHandler(IMFStreamSink *iface, IMFMediaTypeHandler **handler)
{
    IMFMediaTypeHandler_AddRef(*handler = impl_from_IMFStreamSink(iface)->handler);
    return S_OK;
}
static HRESULT WINAPI stream_sink_ProcessSample(IMFStreamSink *iface, IMFSample *sample)
{
    struct stream_sink *stream = impl_from_IMFStreamSink(iface);
    IMFMediaBuffer *buffer;
    DWORD length;
    BYTE *data;

    IMFSample_ConvertToContiguousBuffer(sample, &buffer);
    IMFMediaBuffer_Lock(buffer, &data, NULL, &length);
    IMFByteStream_Write(sink.file, data, length, &length);
    IMFMediaBuffer_Unlock(buffer);
    IMFMediaBuffer_Release(buffer);
    stream->received++;
    return IMFMediaEventQueue_QueueEventParamVar(stream->queue, MEStreamSinkRequestSample, &GUID_NULL, S_OK, NULL);
}
static HRESULT WINAPI stream_sink_PlaceMarker(IMFStreamSink *iface, MFSTREAMSINK_MARKER_TYPE type, const PROPVARIANT *value,
        const PROPVARIANT *context)
{
    struct stream_sink *stream = impl_from_IMFStreamSink(iface);

    /* See release_markers() */
    EnterCriticalSection(&marker_cs);
    if (hold_markers) ++stream->markers;
    else IMFMediaEventQueue_QueueEventParamVar(stream->queue, MEStreamSinkMarker, &GUID_NULL, S_OK, NULL);
    LeaveCriticalSection(&marker_cs);
    return S_OK;
}
static HRESULT WINAPI stream_sink_Flush(IMFStreamSink *iface) { return S_OK; }

static const IMFStreamSinkVtbl stream_sink_vtbl =
{
    stream_sink_QueryInterface, stream_sink_AddRef, stream_sink_Release, stream_sink_GetEvent, stream_sink_BeginGetEvent,
    stream_sink_EndGetEvent, stream_sink_QueueEvent, stream_sink_GetMediaSink, stream_sink_GetIdentifier,
    stream_sink_GetMediaTypeHandler, stream_sink_ProcessSample, stream_sink_PlaceMarker, stream_sink_Flush,
};

static HRESULT WINAPI sink_QueryInterface(IMFMediaSink *iface, REFIID riid, void **out)
{
    *out = NULL;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IMFMediaSink)) *out = iface;
    else if (IsEqualIID(riid, &IID_IMFClockStateSink)) *out = &sink.IMFClockStateSink_iface;
    return *out ? S_OK : E_NOINTERFACE;
}
NO_REFERENCES(sink, IMFMediaSink)

static HRESULT WINAPI sink_GetCharacteristics(IMFMediaSink *iface, DWORD *flags)
{
    *flags = MEDIASINK_FIXED_STREAMS | MEDIASINK_RATELESS;
    return S_OK;
}
static HRESULT WINAPI sink_AddStreamSink(IMFMediaSink *iface, DWORD id, IMFMediaType *type, IMFStreamSink **stream)
{
    return MF_E_STREAMSINKS_FIXED;
}
static HRESULT WINAPI sink_RemoveStreamSink(IMFMediaSink *iface, DWORD id) { return MF_E_STREAMSINKS_FIXED; }
static HRESULT WINAPI sink_GetStreamSinkCount(IMFMediaSink *iface, DWORD *count)
{
    *count = sink.count;
    return S_OK;
}
static HRESULT WINAPI sink_GetStreamSinkByIndex(IMFMediaSink *iface, DWORD index, IMFStreamSink **stream)
{
    if (index >= sink.count) return MF_E_INVALIDINDEX;
    *stream = &sink.list[index]->IMFStreamSink_iface;
    return S_OK;
}
static HRESULT WINAPI sink_GetStreamSinkById(IMFMediaSink *iface, DWORD id, IMFStreamSink **stream)
{
    if (id >= ARRAY_SIZE(sink.streams)) return MF_E_INVALIDSTREAMNUMBER;
    *stream = &sink.streams[id].IMFStreamSink_iface;
    return S_OK;
}
static HRESULT WINAPI sink_SetPresentationClock(IMFMediaSink *iface, IMFPresentationClock *clock)
{
    if (sink.clock)
    {
        IMFPresentationClock_RemoveClockStateSink(sink.clock, &sink.IMFClockStateSink_iface);
        IMFPresentationClock_Release(sink.clock);
    }
    if ((sink.clock = clock))
    {
        IMFPresentationClock_AddRef(clock);
        IMFPresentationClock_AddClockStateSink(clock, &sink.IMFClockStateSink_iface);
    }
    return S_OK;
}
static HRESULT WINAPI sink_GetPresentationClock(IMFMediaSink *iface, IMFPresentationClock **clock)
{
    if (!(*clock = sink.clock)) return MF_E_NO_CLOCK;
    IMFPresentationClock_AddRef(*clock);
    return S_OK;
}
static HRESULT WINAPI sink_Shutdown(IMFMediaSink *iface)
{
    sink_SetPresentationClock(iface, NULL);
    if (sink.file)
    {
        IMFByteStream_Close(sink.file);
        IMFByteStream_Release(sink.file);
        sink.file = NULL;
    }
    sink.shut_down = TRUE;
    return S_OK;
}

static const IMFMediaSinkVtbl sink_vtbl =
{
    sink_QueryInterface, sink_AddRef, sink_Release, sink_GetCharacteristics, sink_AddStreamSink, sink_RemoveStreamSink,
    sink_GetStreamSinkCount, sink_GetStreamSinkByIndex, sink_GetStreamSinkById, sink_SetPresentationClock,
    sink_GetPresentationClock, sink_Shutdown,
};

static HRESULT WINAPI clock_sink_QueryInterface(IMFClockStateSink *iface, REFIID riid, void **out)
{
    return sink_QueryInterface(&sink.IMFMediaSink_iface, riid, out);
}
NO_REFERENCES(clock_sink, IMFClockStateSink)

static void queue_sink_event(MediaEventType type)
{
    unsigned int i;
    for (i = 0; i < sink.count; ++i)
        IMFMediaEventQueue_QueueEventParamVar(sink.list[i]->queue, type, &GUID_NULL, S_OK, NULL);
}
static HRESULT WINAPI clock_sink_OnClockStart(IMFClockStateSink *iface, MFTIME time, LONGLONG offset)
{
    queue_sink_event(MEStreamSinkStarted);
    queue_sink_event(MEStreamSinkRequestSample);
    return S_OK;
}
static HRESULT WINAPI clock_sink_OnClockStop(IMFClockStateSink *iface, MFTIME time)
{
    queue_sink_event(MEStreamSinkStopped);
    return S_OK;
}
static HRESULT WINAPI clock_sink_OnClockPause(IMFClockStateSink *iface, MFTIME time) { return S_OK; }
static HRESULT WINAPI clock_sink_OnClockRestart(IMFClockStateSink *iface, MFTIME time) { return S_OK; }
static HRESULT WINAPI clock_sink_OnClockSetRate(IMFClockStateSink *iface, MFTIME time, float rate) { return S_OK; }

static const IMFClockStateSinkVtbl clock_sink_vtbl =
{
    clock_sink_QueryInterface, clock_sink_AddRef, clock_sink_Release, clock_sink_OnClockStart, clock_sink_OnClockStop,
    clock_sink_OnClockPause, clock_sink_OnClockRestart, clock_sink_OnClockSetRate,
};

static HRESULT WINAPI sink_factory_QueryInterface(IMFSinkClassFactory *iface, REFIID riid, void **out)
{
    BOOL match = IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IMFSinkClassFactory);
    *out = match ? iface : NULL;
    return match ? S_OK : E_NOINTERFACE;
}
NO_REFERENCES(sink_factory, IMFSinkClassFactory)

static HRESULT WINAPI sink_factory_CreateMediaSink(IMFSinkClassFactory *iface, IMFByteStream *stream, IMFMediaType *video_type,
        IMFMediaType *audio_type, IMFMediaSink **out)
{
    IMFMediaType *types[] = { audio_type, video_type };
    unsigned int i;

    sink.IMFMediaSink_iface.lpVtbl = &sink_vtbl;
    sink.IMFClockStateSink_iface.lpVtbl = &clock_sink_vtbl;
    sink.count = 0;
    sink.shut_down = FALSE;
    IMFByteStream_AddRef(sink.file = stream);
    for (i = 0; i < ARRAY_SIZE(types); ++i)
    {
        if (!types[i]) continue;
        sink.list[sink.count++] = &sink.streams[i];
        sink.streams[i].IMFStreamSink_iface.lpVtbl = &stream_sink_vtbl;
        sink.streams[i].received = 0;
        MFCreateEventQueue(&sink.streams[i].queue);
        MFCreateSimpleTypeHandler(&sink.streams[i].handler);
        IMFMediaTypeHandler_SetCurrentMediaType(sink.streams[i].handler, types[i]);
    }
    *out = &sink.IMFMediaSink_iface;
    return S_OK;
}

static const IMFSinkClassFactoryVtbl sink_factory_vtbl =
{
    sink_factory_QueryInterface, sink_factory_AddRef, sink_factory_Release, sink_factory_CreateMediaSink,
};
static IMFSinkClassFactory sink_factory = { &sink_factory_vtbl };

static HRESULT WINAPI sink_class_CreateInstance(IClassFactory *iface, IUnknown *outer, REFIID riid, void **out)
{
    return IMFSinkClassFactory_QueryInterface(&sink_factory, riid, out);
}
static const IClassFactoryVtbl sink_class_vtbl =
{
    factory_QueryInterface, factory_AddRef, factory_Release, sink_class_CreateInstance, factory_LockServer,
};
static IClassFactory sink_class = { &sink_class_vtbl };

/* Tests */

static void test_profile(void)
{
    HRESULT (WINAPI *set[])(IMFTranscodeProfile *, IMFAttributes *) = { NULL, NULL, NULL };
    HRESULT (WINAPI *get[])(IMFTranscodeProfile *, IMFAttributes **) = { NULL, NULL, NULL };
    IMFAttributes *attributes[3], *result;
    IMFTranscodeProfile *profile;
    IUnknown *unknown;
    unsigned int i;
    UINT32 value;
    HRESULT hr;

    hr = MFCreateTranscodeProfile(&profile);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    if (FAILED(hr)) return;

    hr = IMFTranscodeProfile_QueryInterface(profile, &IID_IUnknown, (void **)&unknown);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    IUnknown_Release(unknown);
    hr = IMFTranscodeProfile_QueryInterface(profile, &IID_IMFAttributes, (void **)&unknown);
    ok(hr == E_NOINTERFACE, "Unexpected hr %#lx.\n", hr);

    set[0] = profile->lpVtbl->SetAudioAttributes;
    set[1] = profile->lpVtbl->SetVideoAttributes;
    set[2] = profile->lpVtbl->SetContainerAttributes;
    get[0] = profile->lpVtbl->GetAudioAttributes;
    get[1] = profile->lpVtbl->GetVideoAttributes;
    get[2] = profile->lpVtbl->GetContainerAttributes;

    for (i = 0; i < ARRAY_SIZE(attributes); ++i)
    {
        /* An empty profile answers with nothing, and that is no error */
        result = (void *)0xdeadbeef;
        hr = get[i](profile, &result);
        ok(hr == S_OK, "%u: Unexpected hr %#lx.\n", i, hr);
        ok(!result, "%u: Unexpected pointer %p.\n", i, result);

        MFCreateAttributes(&attributes[i], 1);
        IMFAttributes_SetUINT32(attributes[i], &MF_TRANSCODE_QUALITYVSSPEED, i);
        hr = set[i](profile, attributes[i]);
        ok(hr == S_OK, "%u: Unexpected hr %#lx.\n", i, hr);
    }
    for (i = 0; i < ARRAY_SIZE(attributes); ++i)
    {
        hr = get[i](profile, &result);
        ok(hr == S_OK, "%u: Unexpected hr %#lx.\n", i, hr);
        value = ~0u;
        hr = IMFAttributes_GetUINT32(result, &MF_TRANSCODE_QUALITYVSSPEED, &value);
        ok(hr == S_OK && value == i, "%u: Unexpected value %u.\n", i, value);
        IMFAttributes_Release(result);
    }
    ok(!IMFTranscodeProfile_Release(profile), "Profile is still in use.\n");
    for (i = 0; i < ARRAY_SIZE(attributes); ++i)
        ok(!IMFAttributes_Release(attributes[i]), "%u: Attributes are still in use.\n", i);
}

static IMFTranscodeProfile *create_profile(const GUID *container, const GUID *audio, const GUID *video)
{
    IMFTranscodeProfile *profile;
    IMFAttributes *attributes;
    HRESULT hr;

    hr = MFCreateTranscodeProfile(&profile);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    if (container)
    {
        MFCreateAttributes(&attributes, 1);
        IMFAttributes_SetGUID(attributes, &MF_TRANSCODE_CONTAINERTYPE, container);
        IMFTranscodeProfile_SetContainerAttributes(profile, attributes);
        IMFAttributes_Release(attributes);
    }
    /* Without a major type, like the example in the documentation */
    if (audio)
    {
        MFCreateAttributes(&attributes, 3);
        IMFAttributes_SetGUID(attributes, &MF_MT_SUBTYPE, audio);
        IMFAttributes_SetUINT32(attributes, &MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
        IMFAttributes_SetUINT32(attributes, &MF_MT_AUDIO_NUM_CHANNELS, 2);
        IMFTranscodeProfile_SetAudioAttributes(profile, attributes);
        IMFAttributes_Release(attributes);
    }
    if (video)
    {
        MFCreateAttributes(&attributes, 3);
        IMFAttributes_SetGUID(attributes, &MF_MT_SUBTYPE, video);
        IMFAttributes_SetUINT64(attributes, &MF_MT_FRAME_SIZE, RATIO(320, 240));
        IMFAttributes_SetUINT32(attributes, &MF_MT_AVG_BITRATE, 1000000);
        IMFTranscodeProfile_SetVideoAttributes(profile, attributes);
        IMFAttributes_Release(attributes);
    }
    return profile;
}

static WCHAR path[MAX_PATH];

static LONGLONG get_file_size(void)
{
    WIN32_FILE_ATTRIBUTE_DATA data;

    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &data)) return -1;
    return (LONGLONG)data.nFileSizeHigh << 32 | data.nFileSizeLow;
}

static void write_old_file(void)
{
    HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    DWORD size;

    WriteFile(file, "old", 3, &size, NULL);
    CloseHandle(file);
}

#define check_failure(a, b, c) check_failure_(__LINE__, a, b, c)
static void check_failure_(int line, IMFTranscodeProfile *profile, const WCHAR *file, HRESULT expected)
{
    IMFTopology *topology = (void *)0xdeadbeef;
    HRESULT hr;

    hr = MFCreateTranscodeTopology(&source.IMFMediaSource_iface, file, profile, &topology);
    ok_(__FILE__, line)(hr == expected, "Unexpected hr %#lx, expected %#lx.\n", hr, expected);
    ok_(__FILE__, line)(!topology, "Unexpected topology %p.\n", topology);
    /* A failure must not cost anybody a file */
    ok_(__FILE__, line)(get_file_size() == 3, "The old file is gone.\n");
    IMFTranscodeProfile_Release(profile);
}

static void test_failures(void)
{
    write_old_file();

    check_failure(create_profile(NULL, &MFAudioFormat_AAC, &MFVideoFormat_H264), path, MF_E_TRANSCODE_NO_CONTAINERTYPE);
    check_failure(create_profile(&MFTranscodeContainerType_MPEG4, NULL, NULL), path, MF_E_TRANSCODE_PROFILE_NO_MATCHING_STREAMS);
    check_failure(create_profile(&MFTranscodeContainerType_MPEG4, &MFAudioFormat_AAC, &MFVideoFormat_H264), L"what?.mp4", E_INVALIDARG);
    check_failure(create_profile(&MFTranscodeContainerType_MPEG4, NULL, &MFVideoFormat_WMV3), path, MF_E_TRANSCODE_NO_MATCHING_ENCODER);

    source.selected = 0;
    check_failure(create_profile(&MFTranscodeContainerType_MPEG4, &MFAudioFormat_AAC, NULL), path, MF_E_MEDIA_SOURCE_NO_STREAMS_SELECTED);
    source.selected = 1 << VIDEO;
    check_failure(create_profile(&MFTranscodeContainerType_MPEG4, &MFAudioFormat_AAC, NULL), path,
            MF_E_TRANSCODE_PROFILE_NO_MATCHING_STREAMS);
    source.selected = ~0u;
}

static void check_topology(IMFTopology *topology, BOOL encoded)
{
    WORD i, count = 0, sources = 0, transforms = 0, outputs = 0;
    IMFTopologyNode *node, *next;
    IMFMediaTypeHandler *handler;
    IMFMediaType *type;
    MF_TOPOLOGY_TYPE kind;
    IUnknown *object;
    UINT64 value64 = 0;
    UINT32 value = 0;
    DWORD input;
    HRESULT hr;
    GUID guid;

    hr = IMFTopology_GetNodeCount(topology, &count);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    for (i = 0; i < count; ++i)
    {
        hr = IMFTopology_GetNode(topology, i, &node);
        ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
        IMFTopologyNode_GetNodeType(node, &kind);
        if (kind == MF_TOPOLOGY_SOURCESTREAM_NODE)
        {
            sources++;
            hr = IMFTopologyNode_GetUnknown(node, &MF_TOPONODE_SOURCE, &IID_IMFMediaSource, (void **)&object);
            ok(hr == S_OK && object == (IUnknown *)&source.IMFMediaSource_iface, "Unexpected source, hr %#lx.\n", hr);
            hr = IMFTopologyNode_GetOutput(node, 0, &next, &input);
            ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
            if (SUCCEEDED(hr))
            {
                IMFTopologyNode_GetNodeType(next, &kind);
                ok(kind == (encoded ? MF_TOPOLOGY_TRANSFORM_NODE : MF_TOPOLOGY_OUTPUT_NODE), "Unexpected node %d.\n", kind);
                IMFTopologyNode_Release(next);
            }
        }
        else if (kind == MF_TOPOLOGY_TRANSFORM_NODE) transforms++;
        else if (kind == MF_TOPOLOGY_OUTPUT_NODE)
        {
            outputs++;
            hr = IMFTopologyNode_GetObject(node, &object);
            ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
            hr = IMFStreamSink_GetMediaTypeHandler((IMFStreamSink *)object, &handler);
            ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
            hr = IMFMediaTypeHandler_GetCurrentMediaType(handler, &type);
            ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
            IMFMediaType_GetGUID(type, &MF_MT_SUBTYPE, &guid);
            if (object == (IUnknown *)&sink.streams[VIDEO].IMFStreamSink_iface)
            {
                ok(IsEqualGUID(&guid, encoded ? &MFVideoFormat_H264 : &MFVideoFormat_YUY2), "Unexpected subtype %s.\n", debugstr_guid(&guid));
                hr = IMFMediaType_GetUINT32(type, &MF_MT_INTERLACE_MODE, &value);
                ok(hr == S_OK && value == MFVideoInterlace_Progressive, "Unexpected interlace mode %u.\n", value);
                if (encoded)
                {
                    hr = IMFMediaType_GetUINT64(type, &MF_MT_FRAME_RATE, &value64);
                    ok(hr == S_OK && value64 == RATIO(25, 1), "Unexpected frame rate, hr %#lx.\n", hr);
                }
            }
            else
            {
                ok(IsEqualGUID(&guid, encoded ? &MFAudioFormat_AAC : &MFAudioFormat_PCM), "Unexpected subtype %s.\n", debugstr_guid(&guid));
                hr = IMFMediaType_GetUINT32(type, &MF_MT_AUDIO_SAMPLES_PER_SECOND, &value);
                ok(hr == S_OK && value == 48000, "Unexpected rate %u.\n", value);
                if (encoded)
                {
                    hr = IMFMediaType_GetBlobSize(type, &MF_MT_USER_DATA, &value);
                    ok(hr == S_OK && value == sizeof(codec_data), "No codec data, hr %#lx.\n", hr);
                }
            }
            IMFMediaType_Release(type);
            IMFMediaTypeHandler_Release(handler);
        }
        IMFTopologyNode_Release(node);
    }
    ok(sources == 2, "Unexpected number of sources %u.\n", sources);
    ok(transforms == (encoded ? 2 : 0), "Unexpected number of transforms %u.\n", transforms);
    ok(outputs == 2, "Unexpected number of outputs %u.\n", outputs);
}

/* The session (Wine's code) never ends when the sinks answer the last marker before the session has
 * seen the source's MEEndOfPresentation. These sinks answer at once, so hold the answers until then. */
static void release_markers(void)
{
    unsigned int i;

    EnterCriticalSection(&marker_cs);
    hold_markers = FALSE;
    for (i = 0; i < ARRAY_SIZE(sink.streams); ++i)
        for (; sink.streams[i].markers; --sink.streams[i].markers)
            IMFMediaEventQueue_QueueEventParamVar(sink.streams[i].queue, MEStreamSinkMarker, &GUID_NULL, S_OK, NULL);
    LeaveCriticalSection(&marker_cs);
}

static HRESULT wait_event(IMFMediaSession *session, MediaEventType expected)
{
    DWORD end = GetTickCount() + 20000;
    IMFMediaEvent *event;
    MediaEventType type;
    HRESULT hr, status;

    while (GetTickCount() < end)
    {
        hr = IMFMediaSession_GetEvent(session, MF_EVENT_FLAG_NO_WAIT, &event);
        if (hr == MF_E_NO_EVENTS_AVAILABLE)
        {
            Sleep(10);
            continue;
        }
        if (FAILED(hr)) return hr;
        IMFMediaEvent_GetType(event, &type);
        IMFMediaEvent_GetStatus(event, &status);
        IMFMediaEvent_Release(event);
        if (FAILED(status) || type == expected) return status;
    }
    return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
}

static void test_session(IMFTopology *topology, BOOL encoded)
{
    IMFMediaSession *session;
    PROPVARIANT start;
    unsigned int i;
    HRESULT hr;

    encoders[AUDIO].encoded = encoders[VIDEO].encoded = 0;
    hr = MFCreateMediaSession(NULL, &session);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    hr = IMFMediaSession_SetTopology(session, 0, topology);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    hr = wait_event(session, MESessionTopologySet);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    hold_markers = TRUE;
    PropVariantInit(&start);
    hr = IMFMediaSession_Start(session, &GUID_NULL, &start);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    hr = wait_event(session, MEEndOfPresentation);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    release_markers();
    hr = wait_event(session, MESessionEnded);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    IMFMediaSession_Close(session);
    hr = wait_event(session, MESessionClosed);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);

    for (i = 0; i < 2; ++i)
    {
        ok(sink.streams[i].received == SAMPLE_COUNT, "%u: %u samples written.\n", i, sink.streams[i].received);
        ok(encoders[i].encoded == (encoded ? SAMPLE_COUNT : 0), "%u: %u samples encoded.\n", i, encoders[i].encoded);
    }
    IMFMediaSession_Shutdown(session);
    IMFMediaSession_Release(session);
}

static void test_topology(BOOL encoded)
{
    IMFTranscodeProfile *profile;
    IMFAttributes *attributes;
    IMFTopology *topology;
    HRESULT hr;

    winetest_push_context(encoded ? "Encoded" : "Copied");
    write_old_file();
    reset_source_events();

    profile = create_profile(&MFTranscodeContainerType_MPEG4, encoded ? &MFAudioFormat_AAC : &MFAudioFormat_PCM,
            encoded ? &MFVideoFormat_H264 : &MFVideoFormat_YUY2);
    if (encoded)
    {
        /* Fills in the frame rate */
        IMFTranscodeProfile_GetContainerAttributes(profile, &attributes);
        IMFAttributes_SetUINT32(attributes, &MF_TRANSCODE_ADJUST_PROFILE, MF_TRANSCODE_ADJUST_PROFILE_USE_SOURCE_ATTRIBUTES);
        IMFAttributes_Release(attributes);
    }
    else
    {
        IMFTranscodeProfile_GetAudioAttributes(profile, &attributes);
        IMFAttributes_SetUINT32(attributes, &MF_TRANSCODE_DONOT_INSERT_ENCODER, TRUE);
        IMFAttributes_Release(attributes);
        IMFTranscodeProfile_GetVideoAttributes(profile, &attributes);
        IMFAttributes_SetUINT32(attributes, &MF_TRANSCODE_DONOT_INSERT_ENCODER, TRUE);
        IMFAttributes_Release(attributes);
    }

    hr = MFCreateTranscodeTopology(&source.IMFMediaSource_iface, path, profile, &topology);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    /* Not needed any more, says the documentation */
    IMFTranscodeProfile_Release(profile);
    if (SUCCEEDED(hr))
    {
        check_topology(topology, encoded);
        test_session(topology, encoded);
        IMFTopology_Release(topology);
        if (!sink.shut_down) IMFMediaSink_Shutdown(&sink.IMFMediaSink_iface);
        ok(get_file_size() == 2 * SAMPLE_COUNT * SAMPLE_SIZE, "Unexpected file size %I64d.\n", get_file_size());
    }
    DeleteFileW(path);
    winetest_pop_context();
}

START_TEST(transcode)
{
    WCHAR directory[MAX_PATH];
    DWORD cookie;
    HRESULT hr;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    hr = MFStartup(MF_VERSION, MFSTARTUP_FULL);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);
    GetTempPathW(ARRAY_SIZE(directory), directory);
    GetTempFileNameW(directory, L"mft", 0, path);

    test_profile();
    init_source();
    InitializeCriticalSection(&marker_cs);
    register_encoders();
    hr = CoRegisterClassObject(&CLSID_MFMPEG4SinkClassFactory, (IUnknown *)&sink_class, CLSCTX_INPROC_SERVER,
            REGCLS_MULTIPLEUSE, &cookie);
    ok(hr == S_OK, "Unexpected hr %#lx.\n", hr);

    test_failures();
    test_topology(TRUE);
    test_topology(FALSE);

    CoRevokeClassObject(cookie);
    DeleteFileW(path);
    MFShutdown();
    CoUninitialize();
}
