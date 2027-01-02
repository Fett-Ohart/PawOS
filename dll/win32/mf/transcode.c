/*
 * PROJECT:     PawOS Media Foundation
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Transcode profiles, and the topologies made from them
 */

#include <stdarg.h>

#define COBJMACROS

#include "windef.h"
#include "winbase.h"
#include "mfidl.h"
#include "mfapi.h"
#include "mferror.h"

#include "mf_private.h"

#include "initguid.h"
#include "wine/mfinternal.h"

WINE_DEFAULT_DEBUG_CHANNEL(mfplat);

enum transcode_attributes
{
    TRANSCODE_AUDIO,
    TRANSCODE_VIDEO,
    TRANSCODE_CONTAINER,
    TRANSCODE_COUNT,
};

struct transcode_profile
{
    IMFTranscodeProfile IMFTranscodeProfile_iface;
    LONG refcount;
    CRITICAL_SECTION cs;
    IMFAttributes *attributes[TRANSCODE_COUNT];
};

static struct transcode_profile *impl_from_IMFTranscodeProfile(IMFTranscodeProfile *iface)
{
    return CONTAINING_RECORD(iface, struct transcode_profile, IMFTranscodeProfile_iface);
}

static HRESULT WINAPI transcode_profile_QueryInterface(IMFTranscodeProfile *iface, REFIID riid, void **out)
{
    TRACE("%p, %s, %p.\n", iface, debugstr_guid(riid), out);

    if (IsEqualIID(riid, &IID_IMFTranscodeProfile) || IsEqualIID(riid, &IID_IUnknown))
    {
        *out = iface;
        IMFTranscodeProfile_AddRef(iface);
        return S_OK;
    }

    WARN("Unsupported %s.\n", debugstr_guid(riid));
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI transcode_profile_AddRef(IMFTranscodeProfile *iface)
{
    struct transcode_profile *profile = impl_from_IMFTranscodeProfile(iface);
    return InterlockedIncrement(&profile->refcount);
}

static ULONG WINAPI transcode_profile_Release(IMFTranscodeProfile *iface)
{
    struct transcode_profile *profile = impl_from_IMFTranscodeProfile(iface);
    ULONG refcount = InterlockedDecrement(&profile->refcount);
    unsigned int i;

    if (!refcount)
    {
        for (i = 0; i < TRANSCODE_COUNT; ++i)
        {
            if (profile->attributes[i])
                IMFAttributes_Release(profile->attributes[i]);
        }
        DeleteCriticalSection(&profile->cs);
        free(profile);
    }

    return refcount;
}

static HRESULT transcode_profile_set(IMFTranscodeProfile *iface, enum transcode_attributes which,
        IMFAttributes *attributes)
{
    struct transcode_profile *profile = impl_from_IMFTranscodeProfile(iface);
    IMFAttributes *previous;

    TRACE("%p, %u, %p.\n", iface, which, attributes);

    if (attributes)
        IMFAttributes_AddRef(attributes);

    EnterCriticalSection(&profile->cs);
    previous = profile->attributes[which];
    profile->attributes[which] = attributes;
    LeaveCriticalSection(&profile->cs);

    if (previous)
        IMFAttributes_Release(previous);

    return S_OK;
}

static HRESULT transcode_profile_get(IMFTranscodeProfile *iface, enum transcode_attributes which,
        IMFAttributes **attributes)
{
    struct transcode_profile *profile = impl_from_IMFTranscodeProfile(iface);

    TRACE("%p, %u, %p.\n", iface, which, attributes);

    if (!attributes)
        return E_POINTER;

    /* Nothing set is no error */
    EnterCriticalSection(&profile->cs);
    if ((*attributes = profile->attributes[which]))
        IMFAttributes_AddRef(*attributes);
    LeaveCriticalSection(&profile->cs);

    return S_OK;
}

static HRESULT WINAPI transcode_profile_SetAudioAttributes(IMFTranscodeProfile *iface, IMFAttributes *attributes)
{
    return transcode_profile_set(iface, TRANSCODE_AUDIO, attributes);
}

static HRESULT WINAPI transcode_profile_GetAudioAttributes(IMFTranscodeProfile *iface, IMFAttributes **attributes)
{
    return transcode_profile_get(iface, TRANSCODE_AUDIO, attributes);
}

static HRESULT WINAPI transcode_profile_SetVideoAttributes(IMFTranscodeProfile *iface, IMFAttributes *attributes)
{
    return transcode_profile_set(iface, TRANSCODE_VIDEO, attributes);
}

static HRESULT WINAPI transcode_profile_GetVideoAttributes(IMFTranscodeProfile *iface, IMFAttributes **attributes)
{
    return transcode_profile_get(iface, TRANSCODE_VIDEO, attributes);
}

static HRESULT WINAPI transcode_profile_SetContainerAttributes(IMFTranscodeProfile *iface, IMFAttributes *attributes)
{
    return transcode_profile_set(iface, TRANSCODE_CONTAINER, attributes);
}

static HRESULT WINAPI transcode_profile_GetContainerAttributes(IMFTranscodeProfile *iface, IMFAttributes **attributes)
{
    return transcode_profile_get(iface, TRANSCODE_CONTAINER, attributes);
}

static const IMFTranscodeProfileVtbl transcode_profile_vtbl =
{
    transcode_profile_QueryInterface,
    transcode_profile_AddRef,
    transcode_profile_Release,
    transcode_profile_SetAudioAttributes,
    transcode_profile_GetAudioAttributes,
    transcode_profile_SetVideoAttributes,
    transcode_profile_GetVideoAttributes,
    transcode_profile_SetContainerAttributes,
    transcode_profile_GetContainerAttributes,
};

/***********************************************************************
 *      MFCreateTranscodeProfile (mf.@)
 */
HRESULT WINAPI MFCreateTranscodeProfile(IMFTranscodeProfile **ret)
{
    struct transcode_profile *profile;

    TRACE("%p.\n", ret);

    if (!ret)
        return E_POINTER;
    *ret = NULL;

    if (!(profile = calloc(1, sizeof(*profile))))
        return E_OUTOFMEMORY;

    profile->IMFTranscodeProfile_iface.lpVtbl = &transcode_profile_vtbl;
    profile->refcount = 1;
    InitializeCriticalSection(&profile->cs);

    *ret = &profile->IMFTranscodeProfile_iface;
    return S_OK;
}

/* One stream on its way from the source to the file */
struct transcode_stream
{
    IMFAttributes *attributes;      /* from the profile */
    IMFStreamDescriptor *descriptor;
    IMFMediaType *type;             /* what goes into the file */
    IMFTransform *encoder;          /* NULL if the stream is copied as it is */
    IMFStreamSink *sink;
};

static UINT32 get_uint32(IMFAttributes *attributes, const GUID *key)
{
    UINT32 value;
    return SUCCEEDED(IMFAttributes_GetUINT32(attributes, key, &value)) ? value : 0;
}

static HRESULT copy_attribute(IMFMediaType *dst, IMFMediaType *src, const GUID *key, BOOL overwrite)
{
    PROPVARIANT value;
    HRESULT hr = S_OK;

    if (!overwrite && SUCCEEDED(IMFMediaType_GetItem(dst, key, NULL)))
        return S_OK;

    PropVariantInit(&value);
    if (SUCCEEDED(IMFMediaType_GetItem(src, key, &value)))
    {
        hr = IMFMediaType_SetItem(dst, key, &value);
        PropVariantClear(&value);
    }
    return hr;
}

static HRESULT copy_missing_attributes(IMFMediaType *dst, IMFMediaType *src)
{
    UINT32 i, count;
    HRESULT hr;
    GUID key;

    hr = IMFMediaType_GetCount(src, &count);
    for (i = 0; i < count && SUCCEEDED(hr); ++i)
    {
        if (SUCCEEDED(hr = IMFMediaType_GetItemByIndex(src, i, &key, NULL)))
            hr = copy_attribute(dst, src, &key, FALSE);
    }
    return hr;
}

/* The profile may be less than a media type. What it leaves out is filled in from the source,
 * as far as MF_TRANSCODE_ADJUST_PROFILE asks for it. */
static HRESULT create_output_type(const struct transcode_stream *stream, const GUID *major,
        IMFAttributes *container, IMFMediaType **ret)
{
    /* These describe the picture or the sound, the others how it was encoded before */
    static const GUID *const video[] =
    {
        &MF_MT_FRAME_SIZE, &MF_MT_FRAME_RATE, &MF_MT_PIXEL_ASPECT_RATIO, &MF_MT_INTERLACE_MODE,
        &MF_MT_VIDEO_PRIMARIES, &MF_MT_TRANSFER_FUNCTION, &MF_MT_YUV_MATRIX, &MF_MT_VIDEO_NOMINAL_RANGE,
        &MF_MT_VIDEO_CHROMA_SITING, &MF_MT_VIDEO_LIGHTING,
    };
    static const GUID *const audio[] =
    {
        &MF_MT_AUDIO_SAMPLES_PER_SECOND, &MF_MT_AUDIO_NUM_CHANNELS, &MF_MT_AUDIO_CHANNEL_MASK,
        &MF_MT_AUDIO_BITS_PER_SAMPLE,
    };
    const GUID *const *keys = IsEqualGUID(major, &MFMediaType_Video) ? video : audio;
    unsigned int i, count = IsEqualGUID(major, &MFMediaType_Video) ? ARRAY_SIZE(video) : ARRAY_SIZE(audio);
    BOOL copied = !!get_uint32(stream->attributes, &MF_TRANSCODE_DONOT_INSERT_ENCODER);
    IMFMediaType *type = NULL, *source_type = NULL;
    BOOL has_subtype, same_subtype, use_source;
    IMFMediaTypeHandler *handler;
    GUID subtype, source_subtype;
    UINT32 adjust;
    HRESULT hr;

    if (FAILED(hr = IMFStreamDescriptor_GetMediaTypeHandler(stream->descriptor, &handler)))
        return hr;
    if (FAILED(hr = IMFMediaTypeHandler_GetCurrentMediaType(handler, &source_type)))
        hr = IMFMediaTypeHandler_GetMediaTypeByIndex(handler, 0, &source_type);
    IMFMediaTypeHandler_Release(handler);
    if (FAILED(hr))
        return hr;

    if (SUCCEEDED(hr = MFCreateMediaType(&type)))
        hr = IMFAttributes_CopyAllItems(stream->attributes, (IMFAttributes *)type);
    if (SUCCEEDED(hr))
        hr = IMFMediaType_SetGUID(type, &MF_MT_MAJOR_TYPE, major);

    if (SUCCEEDED(hr))
    {
        has_subtype = SUCCEEDED(IMFMediaType_GetGUID(type, &MF_MT_SUBTYPE, &subtype));
        same_subtype = SUCCEEDED(IMFMediaType_GetGUID(source_type, &MF_MT_SUBTYPE, &source_subtype))
                && (!has_subtype || IsEqualGUID(&subtype, &source_subtype));

        if (FAILED(IMFAttributes_GetUINT32(container, &MF_TRANSCODE_ADJUST_PROFILE, &adjust)))
            adjust = ~0u;
        use_source = copied || adjust == MF_TRANSCODE_ADJUST_PROFILE_USE_SOURCE_ATTRIBUTES;

        /* Nothing between the source and the encoder changes the frame rate */
        if (adjust != ~0u && IsEqualGUID(major, &MFMediaType_Video))
            hr = copy_attribute(type, source_type, &MF_MT_FRAME_RATE, TRUE);

        if (use_source && same_subtype)
            hr = SUCCEEDED(hr) ? copy_missing_attributes(type, source_type) : hr;
        else if (use_source)
        {
            for (i = 0; i < count && SUCCEEDED(hr); ++i)
                hr = copy_attribute(type, source_type, keys[i], FALSE);
        }

        if (SUCCEEDED(hr) && IsEqualGUID(major, &MFMediaType_Video)
                && FAILED(IMFMediaType_GetItem(type, &MF_MT_INTERLACE_MODE, NULL)))
            hr = IMFMediaType_SetUINT32(type, &MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);

        if (SUCCEEDED(hr) && FAILED(IMFMediaType_GetGUID(type, &MF_MT_SUBTYPE, &subtype)))
            hr = MF_E_TRANSCODE_INVALID_PROFILE;
    }

    if (SUCCEEDED(hr))
    {
        if (SUCCEEDED(IMFMediaType_GetItem(type, &MF_TRANSCODE_ENCODINGPROFILE, NULL))
                || SUCCEEDED(IMFMediaType_GetItem(type, &MF_TRANSCODE_QUALITYVSSPEED, NULL)))
            FIXME("Encoding profile and quality are ignored.\n");

        /* For us, not for the encoder */
        IMFMediaType_DeleteItem(type, &MF_TRANSCODE_ENCODINGPROFILE);
        IMFMediaType_DeleteItem(type, &MF_TRANSCODE_QUALITYVSSPEED);
        IMFMediaType_DeleteItem(type, &MF_TRANSCODE_DONOT_INSERT_ENCODER);

        IMFMediaType_AddRef(*ret = type);
    }

    if (type)
        IMFMediaType_Release(type);
    IMFMediaType_Release(source_type);

    return hr;
}

static void unlock_async_transform(IMFTransform *transform)
{
    IMFAttributes *attributes;

    if (SUCCEEDED(IMFTransform_GetAttributes(transform, &attributes)))
    {
        if (get_uint32(attributes, &MF_TRANSFORM_ASYNC))
            IMFAttributes_SetUINT32(attributes, &MF_TRANSFORM_ASYNC_UNLOCK, TRUE);
        IMFAttributes_Release(attributes);
    }
}

/* Encoders may want more in the type than the profile says, such as private data of the codec.
 * They have it in the types they offer. */
static HRESULT set_encoder_type(IMFTransform *encoder, IMFMediaType **type)
{
    IMFMediaType *offered;
    DWORD i = 0;
    BOOL match;
    HRESULT hr;

    if (SUCCEEDED(hr = IMFTransform_SetOutputType(encoder, 0, *type, 0)))
        return hr;

    while (IMFTransform_GetOutputAvailableType(encoder, 0, i++, &offered) == S_OK)
    {
        if (SUCCEEDED(IMFMediaType_Compare(*type, (IMFAttributes *)offered, MF_ATTRIBUTES_MATCH_INTERSECTION, &match))
                && match && SUCCEEDED(copy_missing_attributes(offered, *type))
                && SUCCEEDED(IMFTransform_SetOutputType(encoder, 0, offered, 0)))
        {
            IMFMediaType_Release(*type);
            *type = offered;
            return S_OK;
        }
        IMFMediaType_Release(offered);
    }

    return hr;
}

static HRESULT create_encoder(struct transcode_stream *stream, const GUID *major, BOOL hardware)
{
    UINT32 flags = MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_TRANSCODE_ONLY
            | MFT_ENUM_FLAG_SORTANDFILTER;
    MFT_REGISTER_TYPE_INFO info = {*major};
    IMFActivate **activates;
    IMFMediaType *type;
    UINT32 i, count;
    HRESULT hr;

    if (hardware)
        flags |= MFT_ENUM_FLAG_HARDWARE;
    if (FAILED(hr = IMFMediaType_GetGUID(stream->type, &MF_MT_SUBTYPE, &info.guidSubtype)))
        return hr;
    if (FAILED(hr = MFTEnumEx(IsEqualGUID(major, &MFMediaType_Video) ? MFT_CATEGORY_VIDEO_ENCODER
            : MFT_CATEGORY_AUDIO_ENCODER, flags, NULL, &info, &activates, &count)))
        return hr;

    for (i = 0; i < count; ++i)
    {
        IMFTransform *encoder;

        if (!stream->encoder && SUCCEEDED(IMFActivate_ActivateObject(activates[i], &IID_IMFTransform, (void **)&encoder)))
        {
            unlock_async_transform(encoder);
            if (SUCCEEDED(set_encoder_type(encoder, &stream->type)))
            {
                stream->encoder = encoder;
                /* The type may have got its sequence header only now */
                if (SUCCEEDED(IMFTransform_GetOutputCurrentType(encoder, 0, &type)))
                {
                    IMFMediaType_Release(stream->type);
                    stream->type = type;
                }
            }
            else
            {
                IMFActivate_ShutdownObject(activates[i]);
                IMFTransform_Release(encoder);
            }
        }
        IMFActivate_Release(activates[i]);
    }
    CoTaskMemFree(activates);

    return stream->encoder ? S_OK : MF_E_TRANSCODE_NO_MATCHING_ENCODER;
}

static const CLSID *get_sink_factory(const GUID *container, BOOL *audio_only)
{
    static const struct
    {
        const GUID *container;
        const CLSID *clsid;
        BOOL audio_only;
    }
    factories[] =
    {
        { &MFTranscodeContainerType_MPEG4, &CLSID_MFMPEG4SinkClassFactory },
        { &MFTranscodeContainerType_FMPEG4, &CLSID_MFFMPEG4SinkClassFactory },
        { &MFTranscodeContainerType_3GP, &CLSID_MF3GPSinkClassFactory },
        { &MFTranscodeContainerType_AVI, &CLSID_MFAVISinkClassFactory },
        { &MFTranscodeContainerType_MP3, &CLSID_MFMP3SinkClassFactory, TRUE },
        { &MFTranscodeContainerType_AC3, &CLSID_MFAC3SinkClassFactory, TRUE },
        { &MFTranscodeContainerType_ADTS, &CLSID_MFADTSSinkClassFactory, TRUE },
        { &MFTranscodeContainerType_WAVE, &CLSID_MFWAVESinkClassFactory, TRUE },
    };
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(factories); ++i)
    {
        if (IsEqualGUID(container, factories[i].container))
        {
            *audio_only = factories[i].audio_only;
            return factories[i].clsid;
        }
    }
    return NULL;
}

static HRESULT find_stream_sink(IMFMediaSink *sink, struct transcode_stream *stream, const GUID *major)
{
    IMFMediaTypeHandler *handler;
    IMFStreamSink *stream_sink;
    DWORD i, count;
    GUID guid;
    HRESULT hr;

    if (FAILED(hr = IMFMediaSink_GetStreamSinkCount(sink, &count)))
        return hr;

    for (i = 0; i < count && !stream->sink; ++i)
    {
        if (FAILED(hr = IMFMediaSink_GetStreamSinkByIndex(sink, i, &stream_sink)))
            return hr;
        if (SUCCEEDED(hr = IMFStreamSink_GetMediaTypeHandler(stream_sink, &handler)))
        {
            if (SUCCEEDED(IMFMediaTypeHandler_GetMajorType(handler, &guid)) && IsEqualGUID(&guid, major))
            {
                /* Not every factory passes the type on */
                IMFMediaTypeHandler_SetCurrentMediaType(handler, stream->type);
                IMFStreamSink_AddRef(stream->sink = stream_sink);
            }
            IMFMediaTypeHandler_Release(handler);
        }
        IMFStreamSink_Release(stream_sink);
    }

    return stream->sink ? S_OK : MF_E_INVALIDSTREAMNUMBER;
}

static HRESULT add_node(IMFTopology *topology, MF_TOPOLOGY_TYPE type, IUnknown *object, IMFTopologyNode **ret)
{
    IMFTopologyNode *node;
    HRESULT hr;

    if (FAILED(hr = MFCreateTopologyNode(type, &node)))
        return hr;
    if (object)
        hr = IMFTopologyNode_SetObject(node, object);
    if (SUCCEEDED(hr))
        hr = IMFTopology_AddNode(topology, node);
    if (FAILED(hr))
    {
        IMFTopologyNode_Release(node);
        return hr;
    }

    *ret = node;
    return S_OK;
}

static HRESULT add_branch(IMFTopology *topology, IMFMediaSource *source, IMFPresentationDescriptor *pd,
        const struct transcode_stream *stream)
{
    IMFTopologyNode *source_node = NULL, *encoder_node = NULL, *sink_node = NULL;
    HRESULT hr;

    hr = add_node(topology, MF_TOPOLOGY_SOURCESTREAM_NODE, NULL, &source_node);
    if (SUCCEEDED(hr))
        hr = IMFTopologyNode_SetUnknown(source_node, &MF_TOPONODE_SOURCE, (IUnknown *)source);
    if (SUCCEEDED(hr))
        hr = IMFTopologyNode_SetUnknown(source_node, &MF_TOPONODE_PRESENTATION_DESCRIPTOR, (IUnknown *)pd);
    if (SUCCEEDED(hr))
        hr = IMFTopologyNode_SetUnknown(source_node, &MF_TOPONODE_STREAM_DESCRIPTOR, (IUnknown *)stream->descriptor);

    if (SUCCEEDED(hr))
        hr = add_node(topology, MF_TOPOLOGY_OUTPUT_NODE, (IUnknown *)stream->sink, &sink_node);

    if (SUCCEEDED(hr) && stream->encoder)
    {
        hr = add_node(topology, MF_TOPOLOGY_TRANSFORM_NODE, (IUnknown *)stream->encoder, &encoder_node);
        if (SUCCEEDED(hr))
            hr = IMFTopologyNode_SetOutputPrefType(encoder_node, 0, stream->type);
        if (SUCCEEDED(hr))
            hr = IMFTopologyNode_ConnectOutput(source_node, 0, encoder_node, 0);
        if (SUCCEEDED(hr))
            hr = IMFTopologyNode_ConnectOutput(encoder_node, 0, sink_node, 0);
    }
    else if (SUCCEEDED(hr))
        hr = IMFTopologyNode_ConnectOutput(source_node, 0, sink_node, 0);

    if (source_node)
        IMFTopologyNode_Release(source_node);
    if (encoder_node)
        IMFTopologyNode_Release(encoder_node);
    if (sink_node)
        IMFTopologyNode_Release(sink_node);

    return hr;
}

static BOOL is_valid_path(const WCHAR *path)
{
    if (!wcsncmp(path, L"\\\\?\\", 4))
        path += 4;
    if (!*path)
        return FALSE;
    for (; *path; ++path)
    {
        if (*path < ' ' || wcschr(L"<>\"|?*", *path))
            return FALSE;
    }
    return TRUE;
}

/* Takes the first selected stream of each kind that the profile wants, and deselects all others */
static HRESULT select_streams(IMFPresentationDescriptor *pd, struct transcode_stream *streams)
{
    IMFMediaTypeHandler *handler;
    IMFStreamDescriptor *sd;
    BOOL selected, any = FALSE, used = FALSE;
    unsigned int which;
    DWORD i, count;
    HRESULT hr;
    GUID major;

    if (FAILED(hr = IMFPresentationDescriptor_GetStreamDescriptorCount(pd, &count)))
        return hr;

    for (i = 0; i < count; ++i)
    {
        if (FAILED(hr = IMFPresentationDescriptor_GetStreamDescriptorByIndex(pd, i, &selected, &sd)))
            return hr;
        if (selected)
        {
            any = TRUE;
            which = TRANSCODE_COUNT;
            if (SUCCEEDED(IMFStreamDescriptor_GetMediaTypeHandler(sd, &handler)))
            {
                if (SUCCEEDED(IMFMediaTypeHandler_GetMajorType(handler, &major)))
                {
                    if (IsEqualGUID(&major, &MFMediaType_Audio)) which = TRANSCODE_AUDIO;
                    else if (IsEqualGUID(&major, &MFMediaType_Video)) which = TRANSCODE_VIDEO;
                }
                IMFMediaTypeHandler_Release(handler);
            }
            if (which != TRANSCODE_COUNT && streams[which].attributes && !streams[which].descriptor)
            {
                IMFStreamDescriptor_AddRef(streams[which].descriptor = sd);
                used = TRUE;
            }
            else
                IMFPresentationDescriptor_DeselectStream(pd, i);
        }
        IMFStreamDescriptor_Release(sd);
    }

    if (!any)
        return MF_E_MEDIA_SOURCE_NO_STREAMS_SELECTED;
    return used ? S_OK : MF_E_TRANSCODE_PROFILE_NO_MATCHING_STREAMS;
}

/***********************************************************************
 *      MFCreateTranscodeTopology (mf.@)
 */
HRESULT WINAPI MFCreateTranscodeTopology(IMFMediaSource *source, const WCHAR *path, IMFTranscodeProfile *profile,
        IMFTopology **ret)
{
    static const GUID *const majors[] = { &MFMediaType_Audio, &MFMediaType_Video };
    struct transcode_stream streams[ARRAY_SIZE(majors)] = {{0}};
    IMFPresentationDescriptor *pd = NULL;
    IMFSinkClassFactory *factory = NULL;
    IMFAttributes *container = NULL;
    IMFByteStream *bytestream = NULL;
    IMFTopology *topology = NULL;
    IMFMediaSink *sink = NULL;
    BOOL audio_only, hardware;
    const CLSID *clsid;
    unsigned int i;
    GUID type;
    HRESULT hr;

    TRACE("%p, %s, %p, %p.\n", source, debugstr_w(path), profile, ret);

    if (!ret)
        return E_POINTER;
    *ret = NULL;
    if (!source || !path || !profile || !is_valid_path(path))
        return E_INVALIDARG;

    if (FAILED(hr = IMFTranscodeProfile_GetContainerAttributes(profile, &container)))
        return hr;
    if (!container || FAILED(IMFAttributes_GetGUID(container, &MF_TRANSCODE_CONTAINERTYPE, &type)))
    {
        hr = MF_E_TRANSCODE_NO_CONTAINERTYPE;
        goto done;
    }
    if (!(clsid = get_sink_factory(&type, &audio_only)))
    {
        FIXME("No media sink for container %s.\n", debugstr_guid(&type));
        hr = E_NOTIMPL;
        goto done;
    }
    hardware = get_uint32(container, &MF_TRANSCODE_TOPOLOGYMODE) == MF_TRANSCODE_TOPOLOGYMODE_HARDWARE_ALLOWED;

    if (FAILED(hr = IMFTranscodeProfile_GetAudioAttributes(profile, &streams[TRANSCODE_AUDIO].attributes)))
        goto done;
    if (!audio_only && FAILED(hr = IMFTranscodeProfile_GetVideoAttributes(profile, &streams[TRANSCODE_VIDEO].attributes)))
        goto done;

    if (FAILED(hr = IMFMediaSource_CreatePresentationDescriptor(source, &pd)))
        goto done;
    if (FAILED(hr = select_streams(pd, streams)))
        goto done;

    for (i = 0; i < ARRAY_SIZE(streams); ++i)
    {
        if (!streams[i].descriptor)
            continue;
        if (FAILED(hr = create_output_type(&streams[i], majors[i], container, &streams[i].type)))
            goto done;
        if (!get_uint32(streams[i].attributes, &MF_TRANSCODE_DONOT_INSERT_ENCODER)
                && FAILED(hr = create_encoder(&streams[i], majors[i], hardware)))
            goto done;
    }

    /* The file comes last. It may replace another, which shouldn't be lost for nothing. */
    if (FAILED(hr = CoCreateInstance(clsid, NULL, CLSCTX_INPROC_SERVER, &IID_IMFSinkClassFactory, (void **)&factory)))
    {
        WARN("No media sink for container %s, hr %#lx.\n", debugstr_guid(&type), hr);
        goto done;
    }
    if (FAILED(hr = MFCreateFile(MF_ACCESSMODE_READWRITE, MF_OPENMODE_DELETE_IF_EXIST, MF_FILEFLAGS_NONE, path, &bytestream)))
    {
        if (hr == HRESULT_FROM_WIN32(ERROR_INVALID_NAME))
            hr = E_INVALIDARG;
        goto done;
    }
    if (FAILED(hr = IMFSinkClassFactory_CreateMediaSink(factory, bytestream, streams[TRANSCODE_VIDEO].type,
            streams[TRANSCODE_AUDIO].type, &sink)))
        goto done;

    if (FAILED(hr = MFCreateTopology(&topology)))
        goto done;
    if (hardware && FAILED(hr = IMFTopology_SetUINT32(topology, &MF_TOPOLOGY_HARDWARE_MODE, 1)))
        goto done;
    if (!get_uint32(container, &MF_TRANSCODE_SKIP_METADATA_TRANSFER))
        FIXME("Title, author and so on are not copied to the new file.\n");

    for (i = 0; i < ARRAY_SIZE(streams) && SUCCEEDED(hr); ++i)
    {
        if (!streams[i].descriptor)
            continue;
        if (SUCCEEDED(hr = find_stream_sink(sink, &streams[i], majors[i])))
            hr = add_branch(topology, source, pd, &streams[i]);
    }

    if (SUCCEEDED(hr))
        IMFTopology_AddRef(*ret = topology);

done:
    if (FAILED(hr) && sink)
        IMFMediaSink_Shutdown(sink);
    for (i = 0; i < ARRAY_SIZE(streams); ++i)
    {
        if (streams[i].attributes) IMFAttributes_Release(streams[i].attributes);
        if (streams[i].descriptor) IMFStreamDescriptor_Release(streams[i].descriptor);
        if (streams[i].type) IMFMediaType_Release(streams[i].type);
        if (streams[i].encoder) IMFTransform_Release(streams[i].encoder);
        if (streams[i].sink) IMFStreamSink_Release(streams[i].sink);
    }
    if (topology) IMFTopology_Release(topology);
    if (sink) IMFMediaSink_Release(sink);
    if (bytestream) IMFByteStream_Release(bytestream);
    if (factory) IMFSinkClassFactory_Release(factory);
    if (pd) IMFPresentationDescriptor_Release(pd);
    if (container) IMFAttributes_Release(container);

    return hr;
}
