/*
 * PROJECT:     PawOS Windows Imaging Component
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Reads WebP pictures with libwebp
 *
 * Moving pictures: every frame is handed out as the finished picture somebody would see at that moment,
 * in the full size, so a program doesn't have to put the pieces together.
 */

#include <stdarg.h>

#define COBJMACROS

#include "windef.h"
#include "winbase.h"
#include "objbase.h"

#include "wincodecs_private.h"

#include "wine/debug.h"

#include <webp/decode.h>
#include <webp/demux.h>

WINE_DEFAULT_DEBUG_CHANNEL(wincodecs);

/* A picture has at most 16383 x 16383 dots, and nothing sensible takes more room than this */
#define MAX_WEBP_FILE (512 * 1024 * 1024)

struct webp_decoder
{
    struct decoder decoder;
    BYTE *file;
    WebPData data;
    WebPDemuxer *demux;
    UINT width, height, frame_count;
    BOOL has_alpha, animated;
    BYTE *bits;                 /* a still picture, unpacked when somebody asks for the first dot */
    WebPAnimDecoder *anim;
    const BYTE *canvas;         /* belongs to anim */
    UINT next_frame;            /* canvas shows the one before this */
};

static inline struct webp_decoder *impl_from_decoder(struct decoder *iface)
{
    return CONTAINING_RECORD(iface, struct webp_decoder, decoder);
}

static void webp_reset(struct webp_decoder *This)
{
    if (This->anim) WebPAnimDecoderDelete(This->anim);
    if (This->demux) WebPDemuxDelete(This->demux);
    free(This->bits);
    free(This->file);
    This->anim = NULL;
    This->demux = NULL;
    This->bits = NULL;
    This->file = NULL;
    This->canvas = NULL;
    This->next_frame = 0;
}

static HRESULT CDECL webp_decoder_initialize(struct decoder *iface, IStream *stream, struct decoder_stat *st)
{
    struct webp_decoder *This = impl_from_decoder(iface);
    WebPBitstreamFeatures features;
    ULONGLONG size;
    ULONG got;
    HRESULT hr;

    webp_reset(This);

    hr = stream_getsize(stream, &size);
    if (SUCCEEDED(hr))
        hr = stream_seek(stream, 0, STREAM_SEEK_SET, NULL);
    if (FAILED(hr))
        return hr;
    if (size < 12 || size > MAX_WEBP_FILE)
        return WINCODEC_ERR_BADIMAGE;

    This->file = malloc((SIZE_T)size);
    if (!This->file)
        return E_OUTOFMEMORY;

    hr = stream_read(stream, This->file, (ULONG)size, &got);
    if (FAILED(hr))
        goto fail;

    hr = WINCODEC_ERR_BADHEADER;
    if (got < 12 || memcmp(This->file, "RIFF", 4) || memcmp(This->file + 8, "WEBP", 4))
        goto fail;

    This->data.bytes = This->file;
    This->data.size = got;
    if (WebPGetFeatures(This->file, got, &features) != VP8_STATUS_OK)
        goto fail;

    hr = WINCODEC_ERR_BADIMAGE;
    This->demux = WebPDemux(&This->data);
    if (!This->demux)
        goto fail;

    This->width = WebPDemuxGetI(This->demux, WEBP_FF_CANVAS_WIDTH);
    This->height = WebPDemuxGetI(This->demux, WEBP_FF_CANVAS_HEIGHT);
    This->frame_count = WebPDemuxGetI(This->demux, WEBP_FF_FRAME_COUNT);
    This->animated = features.has_animation;
    This->has_alpha = features.has_alpha || features.has_animation;
    if (!This->width || !This->height || !This->frame_count)
        goto fail;
    if (!This->animated)
        This->frame_count = 1;

    st->frame_count = This->frame_count;
    st->flags = WICBitmapDecoderCapabilityCanDecodeAllImages |
                WICBitmapDecoderCapabilityCanDecodeSomeImages;
    return S_OK;

fail:
    webp_reset(This);
    return hr;
}

static HRESULT CDECL webp_decoder_get_frame_info(struct decoder *iface, UINT frame, struct decoder_frame *info)
{
    struct webp_decoder *This = impl_from_decoder(iface);

    memset(info, 0, sizeof(*info));
    info->width = This->width;
    info->height = This->height;
    info->bpp = This->has_alpha ? 32 : 24;
    info->pixel_format = This->has_alpha ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat24bppBGR;
    info->dpix = info->dpiy = 96.0;
    info->num_color_contexts = (WebPDemuxGetI(This->demux, WEBP_FF_FORMAT_FLAGS) & ICCP_FLAG) ? 1 : 0;
    return S_OK;
}

static HRESULT webp_unpack_still(struct webp_decoder *This)
{
    const UINT stride = This->width * (This->has_alpha ? 4 : 3);
    const ULONGLONG size = (ULONGLONG)stride * This->height;
    BYTE *done;

    if (This->bits)
        return S_OK;
    if (size > MAXLONG)
        return E_OUTOFMEMORY;

    This->bits = malloc((SIZE_T)size);
    if (!This->bits)
        return E_OUTOFMEMORY;

    if (This->has_alpha)
        done = WebPDecodeBGRAInto(This->data.bytes, This->data.size, This->bits, (SIZE_T)size, stride);
    else
        done = WebPDecodeBGRInto(This->data.bytes, This->data.size, This->bits, (SIZE_T)size, stride);
    if (!done)
    {
        free(This->bits);
        This->bits = NULL;
        return WINCODEC_ERR_BADIMAGE;
    }
    return S_OK;
}

static HRESULT webp_unpack_frame(struct webp_decoder *This, UINT frame)
{
    int timestamp;

    if (This->canvas && This->next_frame == frame + 1)
        return S_OK;

    if (!This->anim)
    {
        WebPAnimDecoderOptions options;
        if (!WebPAnimDecoderOptionsInit(&options))
            return E_FAIL;
        options.color_mode = MODE_BGRA;
        options.use_threads = 0;
        This->anim = WebPAnimDecoderNew(&This->data, &options);
        if (!This->anim)
            return E_OUTOFMEMORY;
        This->next_frame = 0;
    }

    /* Frames build on each other: going back means starting over */
    if (This->next_frame > frame)
    {
        WebPAnimDecoderReset(This->anim);
        This->next_frame = 0;
    }

    while (This->next_frame <= frame)
    {
        uint8_t *canvas;
        if (!WebPAnimDecoderGetNext(This->anim, &canvas, &timestamp))
        {
            This->canvas = NULL;
            WebPAnimDecoderReset(This->anim);
            This->next_frame = 0;
            return WINCODEC_ERR_BADIMAGE;
        }
        This->canvas = canvas;
        This->next_frame++;
    }
    return S_OK;
}

static HRESULT CDECL webp_decoder_copy_pixels(struct decoder *iface, UINT frame,
    const WICRect *prc, UINT stride, UINT buffersize, BYTE *buffer)
{
    struct webp_decoder *This = impl_from_decoder(iface);
    const UINT bpp = This->has_alpha ? 32 : 24;
    HRESULT hr;

    hr = This->animated ? webp_unpack_frame(This, frame) : webp_unpack_still(This);
    if (FAILED(hr))
        return hr;

    return copy_pixels(bpp, This->animated ? This->canvas : This->bits, This->width, This->height,
                       This->width * bpp / 8, prc, stride, buffersize, buffer);
}

static HRESULT CDECL webp_decoder_get_metadata_blocks(struct decoder *iface, UINT frame,
    UINT *count, struct decoder_block **blocks)
{
    *count = 0;
    *blocks = NULL;
    return S_OK;
}

static HRESULT CDECL webp_decoder_get_color_context(struct decoder *iface, UINT frame, UINT num,
    BYTE **data, DWORD *datasize)
{
    struct webp_decoder *This = impl_from_decoder(iface);
    WebPChunkIterator chunk;
    HRESULT hr = S_OK;

    if (!WebPDemuxGetChunk(This->demux, "ICCP", 1, &chunk))
        return WINCODEC_ERR_BADIMAGE;

    *data = malloc(chunk.chunk.size);
    if (*data)
    {
        memcpy(*data, chunk.chunk.bytes, chunk.chunk.size);
        *datasize = (DWORD)chunk.chunk.size;
    }
    else
        hr = E_OUTOFMEMORY;

    WebPDemuxReleaseChunkIterator(&chunk);
    return hr;
}

static void CDECL webp_decoder_destroy(struct decoder *iface)
{
    struct webp_decoder *This = impl_from_decoder(iface);

    webp_reset(This);
    free(This);
}

static const struct decoder_funcs webp_decoder_vtable =
{
    webp_decoder_initialize,
    webp_decoder_get_frame_info,
    webp_decoder_copy_pixels,
    webp_decoder_get_metadata_blocks,
    webp_decoder_get_color_context,
    webp_decoder_destroy
};

HRESULT WebpDecoder_CreateInstance(REFIID iid, void **ppv)
{
    struct webp_decoder *This;
    struct decoder_info info;

    TRACE("(%s,%p)\n", debugstr_guid(iid), ppv);

    This = calloc(1, sizeof(*This));
    if (!This)
        return E_OUTOFMEMORY;

    This->decoder.vtable = &webp_decoder_vtable;
    info.container_format = GUID_ContainerFormatWebp;
    info.block_format = GUID_ContainerFormatWebp;
    info.clsid = CLSID_WICWebpDecoder;

    return CommonDecoder_CreateInstance(&This->decoder, &info, iid, ppv);
}
