/*
 * PROJECT:     PawOS DirectShow capture
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Cameras for the capture filter, in the place of Wine's v4l.c
 */

#include "qcap_private.h"
#include <dvdmedia.h>
#include <camclient.h>

WINE_DEFAULT_DEBUG_CHANNEL(quartz);

/* What a program can choose: each format as the camera sends it, and after
 * those the same ones turned into RGB for programs that know nothing else. */
struct caps
{
    UINT format;        /* of the camera */
    BOOL convert;
    AM_MEDIA_TYPE mt;
    VIDEOINFOHEADER info;
    VIDEO_STREAM_CONFIG_CAPS config;
};

struct camera
{
    PCAM_CLIENT client;
    struct caps *caps;
    UINT caps_count;
    const struct caps *current;
    REFERENCE_TIME interval;
    BOOL started;
};

static struct camera *get_camera( video_capture_device_t device )
{
    return (struct camera *)(ULONG_PTR)device;
}

REFERENCE_TIME pawcam_time(void)
{
    return (REFERENCE_TIME)GetTickCount64() * 10000;
}

static HRESULT hr_from_error( DWORD error )
{
    switch (error)
    {
        case ERROR_SUCCESS: return S_OK;
        /* This is what programs know as "somebody else uses the camera" */
        case ERROR_BUSY: return HRESULT_FROM_WIN32( ERROR_NO_SYSTEM_RESOURCES );
        case ERROR_ACCESS_DENIED: return E_ACCESSDENIED;
        case ERROR_NOT_SUPPORTED: return E_PROP_ID_UNSUPPORTED;
        default: return HRESULT_FROM_WIN32( error );
    }
}

static void fill_caps( struct caps *caps, const PAWCAM_FORMAT *format, UINT index, BOOL convert )
{
    UINT i, depth, size;
    ULONG fastest = ~0u, slowest = 0;

    memset( caps, 0, sizeof(*caps) );
    caps->format = index;
    caps->convert = convert;

    if (convert)
    {
        depth = 24;
        size = ((format->Width * 3 + 3) & ~3) * format->Height;
        caps->mt.subtype = MEDIASUBTYPE_RGB24;
        caps->info.bmiHeader.biCompression = BI_RGB;
    }
    else
    {
        depth = format->BitCount ? format->BitCount : 24;
        size = format->BitCount ? format->MaxFrameSize
                                : max( format->MaxFrameSize, format->Width * format->Height * 3 );
        caps->mt.subtype = MEDIATYPE_Video; /* the tail of all FourCC types */
        caps->mt.subtype.Data1 = format->FourCC;
        caps->info.bmiHeader.biCompression = format->FourCC;
    }

    for (i = 0; i < (format->IntervalCount ? format->IntervalCount : 2); i++)
    {
        if (!format->Interval[i]) continue;
        fastest = min( fastest, format->Interval[i] );
        slowest = max( slowest, format->Interval[i] );
    }
    if (!slowest) fastest = slowest = 333333;

    caps->info.bmiHeader.biSize = sizeof(caps->info.bmiHeader);
    caps->info.bmiHeader.biWidth = format->Width;
    caps->info.bmiHeader.biHeight = format->Height;
    caps->info.bmiHeader.biPlanes = 1;
    caps->info.bmiHeader.biBitCount = depth;
    caps->info.bmiHeader.biSizeImage = size;
    SetRect( &caps->info.rcSource, 0, 0, format->Width, format->Height );
    caps->info.rcTarget = caps->info.rcSource;
    caps->info.AvgTimePerFrame = format->DefaultInterval ? format->DefaultInterval : 333333;
    caps->info.dwBitRate = min( (ULONGLONG)size * 8 * 10000000 / caps->info.AvgTimePerFrame, MAXLONG );

    caps->mt.majortype = MEDIATYPE_Video;
    caps->mt.formattype = FORMAT_VideoInfo;
    caps->mt.bFixedSizeSamples = convert || format->BitCount;
    caps->mt.lSampleSize = size;
    caps->mt.cbFormat = sizeof(VIDEOINFOHEADER);

    caps->config.guid = FORMAT_VideoInfo;
    caps->config.InputSize.cx = caps->config.MinCroppingSize.cx = caps->config.MaxCroppingSize.cx = format->Width;
    caps->config.InputSize.cy = caps->config.MinCroppingSize.cy = caps->config.MaxCroppingSize.cy = format->Height;
    caps->config.CropGranularityX = caps->config.CropGranularityY = 1;
    caps->config.CropAlignX = caps->config.CropAlignY = 1;
    caps->config.MinOutputSize = caps->config.MaxOutputSize = caps->config.InputSize;
    caps->config.OutputGranularityX = caps->config.OutputGranularityY = 1;
    caps->config.MinFrameInterval = fastest;
    caps->config.MaxFrameInterval = slowest;
    caps->config.MinBitsPerSecond = min( (ULONGLONG)size * 8 * 10000000 / slowest, MAXLONG );
    caps->config.MaxBitsPerSecond = min( (ULONGLONG)size * 8 * 10000000 / fastest, MAXLONG );
}

static const struct caps *find_caps( struct camera *camera, const AM_MEDIA_TYPE *mt, REFERENCE_TIME *interval )
{
    const BITMAPINFOHEADER *header;
    UINT i;

    if (!mt->pbFormat || !IsEqualGUID( &mt->majortype, &MEDIATYPE_Video ))
        return NULL;

    if (IsEqualGUID( &mt->formattype, &FORMAT_VideoInfo ) && mt->cbFormat >= sizeof(VIDEOINFOHEADER))
        header = &((VIDEOINFOHEADER *)mt->pbFormat)->bmiHeader;
    else
        return NULL;

    if (interval) *interval = ((VIDEOINFOHEADER *)mt->pbFormat)->AvgTimePerFrame;

    for (i = 0; i < camera->caps_count; i++)
    {
        if (IsEqualGUID( &mt->subtype, &camera->caps[i].mt.subtype )
                && header->biWidth == camera->caps[i].info.bmiHeader.biWidth
                && header->biHeight == camera->caps[i].info.bmiHeader.biHeight)
            return &camera->caps[i];
    }

    return NULL;
}

static HRESULT copy_type( const struct camera *camera, const struct caps *caps, AM_MEDIA_TYPE *mt, VIDEOINFOHEADER *format )
{
    *mt = caps->mt;
    *format = caps->info;
    if (caps == camera->current && camera->interval)
        format->AvgTimePerFrame = camera->interval;
    return S_OK;
}

HRESULT pawcam_create( const struct create_params *params )
{
    struct camera *camera;
    WCHAR path[MAX_PATH];
    UINT count, pass, i;
    DWORD error;

    if (!params->path)
    {
        if (!CamEnum( params->index, path, ARRAYSIZE(path), NULL, 0 ))
            return HRESULT_FROM_WIN32( ERROR_DEVICE_NOT_CONNECTED );
    }

    if (!(camera = calloc( 1, sizeof(*camera) )))
        return E_OUTOFMEMORY;

    if ((error = CamOpen( params->path ? params->path : path, &camera->client )))
    {
        WARN( "Failed to open %s, error %lu.\n", debugstr_w(params->path ? params->path : path), error );
        free( camera );
        return hr_from_error( error );
    }

    count = CamFormatCount( camera->client );
    if (!(camera->caps = calloc( count, 2 * sizeof(*camera->caps) )))
    {
        CamClose( camera->client );
        free( camera );
        return E_OUTOFMEMORY;
    }

    /* Plain pictures first: programs that take the first best thing can use them */
    for (pass = 0; pass < 3; pass++)
    {
        for (i = 0; i < count; i++)
        {
            const PAWCAM_FORMAT *format = CamFormat( camera->client, i );

            if (pass < 2 ? (!format->BitCount) == (pass == 1) : CamCanConvert( format ))
                fill_caps( &camera->caps[camera->caps_count++], format, i, pass == 2 );
        }
    }

    for (i = 0; i < camera->caps_count; i++)
        camera->caps[i].mt.pbFormat = (BYTE *)&camera->caps[i].info;

    *params->device = (ULONG_PTR)camera;
    return S_OK;
}

HRESULT pawcam_destroy( const struct destroy_params *params )
{
    struct camera *camera = get_camera( params->device );

    CamClose( camera->client );
    free( camera->caps );
    free( camera );
    return S_OK;
}

HRESULT pawcam_start( const struct start_params *params )
{
    struct camera *camera = get_camera( params->device );
    REFERENCE_TIME interval;
    const struct caps *caps;
    DWORD error;

    if (camera->started) return S_OK;

    if (!(caps = find_caps( camera, params->mt, &interval )))
        return VFW_E_TYPE_NOT_ACCEPTED;

    if ((error = CamStart( camera->client, caps->format, interval > 0 ? (ULONG)min( interval, MAXLONG ) : 0 )))
        return hr_from_error( error );

    camera->current = caps;
    camera->started = TRUE;
    return S_OK;
}

HRESULT pawcam_stop( const struct destroy_params *params )
{
    struct camera *camera = get_camera( params->device );

    if (camera->started)
    {
        camera->started = FALSE;
        CamStop( camera->client );
    }
    return S_OK;
}

HRESULT pawcam_check_format( const struct check_format_params *params )
{
    struct camera *camera = get_camera( params->device );

    return camera && find_caps( camera, params->mt, NULL ) ? S_OK : S_FALSE;
}

HRESULT pawcam_set_format( const struct set_format_params *params )
{
    struct camera *camera = get_camera( params->device );
    REFERENCE_TIME interval;
    const struct caps *caps;

    if (!(caps = find_caps( camera, params->mt, &interval )))
        return VFW_E_INVALIDMEDIATYPE;

    camera->current = caps;
    camera->interval = interval;
    return S_OK;
}

HRESULT pawcam_get_format( const struct get_format_params *params )
{
    struct camera *camera = get_camera( params->device );

    return copy_type( camera, camera->current ? camera->current : &camera->caps[0], params->mt, params->format );
}

HRESULT pawcam_get_media_type( const struct get_media_type_params *params )
{
    struct camera *camera = get_camera( params->device );

    if (!camera) return VFW_S_NO_MORE_ITEMS;

    if (camera->current)
        return params->index ? VFW_S_NO_MORE_ITEMS
                             : copy_type( camera, camera->current, params->mt, params->format );

    if (params->index >= camera->caps_count) return VFW_S_NO_MORE_ITEMS;
    return copy_type( camera, &camera->caps[params->index], params->mt, params->format );
}

HRESULT pawcam_get_caps( const struct get_caps_params *params )
{
    struct camera *camera = get_camera( params->device );
    const struct caps *caps = &camera->caps[params->index];

    *params->caps = caps->config;
    *params->mt = caps->mt;
    *params->format = caps->info;
    return S_OK;
}

HRESULT pawcam_get_caps_count( const struct get_caps_count_params *params )
{
    *params->count = get_camera( params->device )->caps_count;
    return S_OK;
}

HRESULT pawcam_get_prop_range( const struct get_prop_range_params *params )
{
    PAWCAM_PROPERTY property;
    DWORD error;

    if ((error = CamGetProperty( get_camera( params->device )->client, params->property, &property )))
        return hr_from_error( error );

    *params->min = property.Minimum;
    *params->max = property.Maximum;
    *params->step = property.Step;
    *params->default_value = property.Default;
    *params->flags = property.Capabilities;
    return S_OK;
}

HRESULT pawcam_get_prop( const struct get_prop_params *params )
{
    PAWCAM_PROPERTY property;
    DWORD error;

    if ((error = CamGetProperty( get_camera( params->device )->client, params->property, &property )))
        return hr_from_error( error );

    *params->value = property.Value;
    *params->flags = property.Flags;
    return S_OK;
}

HRESULT pawcam_set_prop( const struct set_prop_params *params )
{
    return hr_from_error( CamSetProperty( get_camera( params->device )->client,
                                          params->property, params->value, params->flags ) );
}

/* S_FALSE: no picture this time */
HRESULT pawcam_read_frame( struct read_frame_params *params )
{
    struct camera *camera = get_camera( params->device );
    const struct caps *caps = camera->current;
    const PAWCAM_FORMAT *format;
    PAWCAM_FRAME frame;
    const BYTE *data;
    DWORD error;

    error = CamRead( camera->client, &data, &frame );
    if (error == ERROR_DEVICE_NOT_CONNECTED || error == ERROR_INVALID_HANDLE)
        return hr_from_error( error );
    if (error)
    {
        /* Too slow, or just switched off */
        if (error != ERROR_SEM_TIMEOUT) Sleep( 10 );
        return S_FALSE;
    }

    if (caps->convert)
    {
        LONG stride = (caps->info.bmiHeader.biWidth * 3 + 3) & ~3;

        format = CamFormat( camera->client, caps->format );
        if (params->size < caps->info.bmiHeader.biSizeImage)
            return S_FALSE;

        /* The last line comes first in this kind of picture */
        if (!CamToBgr( format, data, frame.Size, (BYTE *)params->data + stride * (format->Height - 1), -stride, 3 ))
            return S_FALSE;
        params->size = caps->info.bmiHeader.biSizeImage;
    }
    else
    {
        if (frame.Size > params->size)
        {
            WARN( "Picture of %lu bytes, space for %u.\n", frame.Size, params->size );
            return S_FALSE;
        }
        memcpy( params->data, data, frame.Size );
        params->size = frame.Size;
    }

    params->time = frame.Time;
    return S_OK;
}
