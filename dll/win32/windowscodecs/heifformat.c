/*
 * PROJECT:     PawOS Windows Imaging Component
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Reads AVIF and iPhone (HEIC) pictures with libavif
 *
 * The decoders, dav1d and libde265, aren't part of PawOS. The user can have them fetched, see media/pawos/PICTURES.md.
 * Without them, WINCODEC_ERR_COMPONENTNOTFOUND is the answer, as in a Windows without the extensions from its store.
 *
 * The files can say how to crop, turn and mirror the picture. That is done here, as the format wants it, so programs
 * get the finished picture.
 */

#include <stdarg.h>

#define COBJMACROS

#include "windef.h"
#include "winbase.h"
#include "objbase.h"

#include "wincodecs_private.h"

#include "wine/debug.h"

#include <avif/avif.h>
#include <pawos_extras.h>

WINE_DEFAULT_DEBUG_CHANNEL(wincodecs);

#define MAX_HEIF_FILE (512 * 1024 * 1024)

struct heif_decoder
{
    struct decoder decoder;
    BYTE *file;
    avifDecoder *avif;
    avifCropRect crop;          /* the part to show, before turning */
    UINT coded_width, coded_height;
    UINT width, height;         /* what the program sees */
    UINT bytespp;
    BYTE *bits;                 /* the finished picture */
    UINT frame;                 /* which one is in bits */
};

static inline struct heif_decoder *impl_from_decoder(struct decoder *iface)
{
    return CONTAINING_RECORD(iface, struct heif_decoder, decoder);
}

static void heif_reset(struct heif_decoder *This)
{
    if (This->avif) avifDecoderDestroy(This->avif);
    free(This->bits);
    free(This->file);
    This->avif = NULL;
    This->bits = NULL;
    This->file = NULL;
}

/* The file begins with a list of the kinds it belongs to */
static BOOL heif_is_kind(const BYTE *file, ULONG size, const char *kind)
{
    const ULONG box = min(size, ((ULONG)file[0] << 24) | (file[1] << 16) | (file[2] << 8) | file[3]);
    ULONG pos;

    for (pos = 8; box >= 4 && pos <= box - 4; pos += 4)
    {
        if (pos != 12 && !memcmp(file + pos, kind, 4)) /* 12 is a version number */
            return TRUE;
    }
    return FALSE;
}

static HRESULT CDECL heif_decoder_initialize(struct decoder *iface, IStream *stream, struct decoder_stat *st)
{
    struct heif_decoder *This = impl_from_decoder(iface);
    const avifImage *image;
    avifResult result;
    ULONGLONG size;
    BOOL found;
    ULONG got;
    HRESULT hr;

    heif_reset(This);

    hr = stream_getsize(stream, &size);
    if (SUCCEEDED(hr))
        hr = stream_seek(stream, 0, STREAM_SEEK_SET, NULL);
    if (FAILED(hr))
        return hr;
    if (size < 12 || size > MAX_HEIF_FILE)
        return WINCODEC_ERR_BADIMAGE;

    This->file = malloc((SIZE_T)size);
    This->avif = avifDecoderCreate();
    if (!This->file || !This->avif)
    {
        heif_reset(This);
        return E_OUTOFMEMORY;
    }

    hr = stream_read(stream, This->file, (ULONG)size, &got);
    if (FAILED(hr))
        goto fail;

    hr = WINCODEC_ERR_BADHEADER;
    if (got < 12 || memcmp(This->file + 4, "ftyp", 4))
        goto fail;
    if (heif_is_kind(This->file, got, "avif") || heif_is_kind(This->file, got, "avis"))
        found = PawExtras_HaveDav1d();
    else if (heif_is_kind(This->file, got, "heic") || heif_is_kind(This->file, got, "heix"))
    {
        found = PawExtras_HaveDe265();
        /* some have a short film with them */
        This->avif->requestedSource = AVIF_DECODER_SOURCE_PRIMARY_ITEM;
    }
    else
        goto fail;
    if (!found)
    {
        WARN("The decoder is not in PawOS Extras\n");
        hr = WINCODEC_ERR_COMPONENTNOTFOUND;
        goto fail;
    }

    /* Older writers forgot small things that are only needed to be strict */
    This->avif->strictFlags = AVIF_STRICT_CLAP_VALID;
    This->avif->ignoreExif = AVIF_TRUE;
    This->avif->ignoreXMP = AVIF_TRUE;

    result = avifDecoderSetIOMemory(This->avif, This->file, got);
    if (result == AVIF_RESULT_OK)
        result = avifDecoderParse(This->avif);
    if (result != AVIF_RESULT_OK)
    {
        WARN("%s (%s)\n", avifResultToString(result), This->avif->diag.error);
        hr = (result == AVIF_RESULT_INVALID_FTYP) ? WINCODEC_ERR_BADHEADER :
             (result == AVIF_RESULT_OUT_OF_MEMORY) ? E_OUTOFMEMORY : WINCODEC_ERR_BADIMAGE;
        goto fail;
    }

    hr = WINCODEC_ERR_BADIMAGE;
    image = This->avif->image;
    if (This->avif->imageCount < 1 || !image->width || !image->height)
        goto fail;

    This->coded_width = image->width;
    This->coded_height = image->height;
    This->bytespp = This->avif->alphaPresent ? 4 : 3;

    This->crop.x = This->crop.y = 0;
    This->crop.width = image->width;
    This->crop.height = image->height;
    if ((image->transformFlags & AVIF_TRANSFORM_CLAP) &&
        !avifCropRectFromCleanApertureBox(&This->crop, &image->clap, image->width, image->height, &This->avif->diag))
        goto fail;

    This->width = This->crop.width;
    This->height = This->crop.height;
    if ((image->transformFlags & AVIF_TRANSFORM_IROT) && (image->irot.angle & 1))
    {
        This->width = This->crop.height;
        This->height = This->crop.width;
    }

    st->frame_count = This->avif->imageCount;
    st->flags = WICBitmapDecoderCapabilityCanDecodeAllImages |
                WICBitmapDecoderCapabilityCanDecodeSomeImages;
    return S_OK;

fail:
    heif_reset(This);
    return hr;
}

static HRESULT CDECL heif_decoder_get_frame_info(struct decoder *iface, UINT frame, struct decoder_frame *info)
{
    struct heif_decoder *This = impl_from_decoder(iface);

    memset(info, 0, sizeof(*info));
    info->width = This->width;
    info->height = This->height;
    info->bpp = This->bytespp * 8;
    info->pixel_format = (This->bytespp == 4) ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat24bppBGR;
    info->dpix = info->dpiy = 96.0;
    info->num_color_contexts = This->avif->image->icc.size ? 1 : 0;
    return S_OK;
}

/* Crops, then turns, then mirrors: the order the format prescribes */
static void heif_put_upright(struct heif_decoder *This, const BYTE *from, SIZE_T from_stride, BYTE *to)
{
    const avifImage *image = This->avif->image;
    const UINT angle = (image->transformFlags & AVIF_TRANSFORM_IROT) ? (image->irot.angle & 3) : 0;
    const BOOL mirror = (image->transformFlags & AVIF_TRANSFORM_IMIR) != 0;
    const UINT cx = This->crop.width, cy = This->crop.height, bytespp = This->bytespp;
    UINT x, y;

    from += This->crop.y * from_stride + This->crop.x * bytespp;

    for (y = 0; y < This->height; y++)
    {
        for (x = 0; x < This->width; x++)
        {
            UINT tx = x, ty = y, sx, sy;
            const BYTE *dot;

            if (mirror && image->imir.axis == 0) ty = This->height - 1 - y;
            if (mirror && image->imir.axis == 1) tx = This->width - 1 - x;

            switch (angle) /* quarter turns to the left */
            {
                case 1:  sx = cx - 1 - ty; sy = tx;          break;
                case 2:  sx = cx - 1 - tx; sy = cy - 1 - ty; break;
                case 3:  sx = ty;          sy = cy - 1 - tx; break;
                default: sx = tx;          sy = ty;          break;
            }

            dot = from + sy * from_stride + sx * bytespp;
            to[0] = dot[0];
            to[1] = dot[1];
            to[2] = dot[2];
            if (bytespp == 4) to[3] = dot[3];
            to += bytespp;
        }
    }
}

static HRESULT heif_unpack(struct heif_decoder *This, UINT frame)
{
    const ULONGLONG size = (ULONGLONG)This->coded_width * This->coded_height * This->bytespp;
    const avifImage *image = This->avif->image;
    avifRGBImage rgb;
    avifResult result;
    BYTE *bits;

    if (This->bits && This->frame == frame)
        return S_OK;
    if (size > MAXLONG)
        return E_OUTOFMEMORY;

    free(This->bits);
    This->bits = NULL;

    result = avifDecoderNthImage(This->avif, frame);
    if (result != AVIF_RESULT_OK)
    {
        WARN("frame %u: %s (%s)\n", frame, avifResultToString(result), This->avif->diag.error);
        return (result == AVIF_RESULT_OUT_OF_MEMORY) ? E_OUTOFMEMORY : WINCODEC_ERR_BADIMAGE;
    }

    /* The sizes were already told, from the outside of the file */
    if (image->width != This->coded_width || image->height != This->coded_height)
        return WINCODEC_ERR_BADIMAGE;

    bits = malloc((SIZE_T)size);
    if (!bits)
        return E_OUTOFMEMORY;

    avifRGBImageSetDefaults(&rgb, image);
    rgb.depth = 8;
    rgb.format = (This->bytespp == 4) ? AVIF_RGB_FORMAT_BGRA : AVIF_RGB_FORMAT_BGR;
    rgb.pixels = bits;
    rgb.rowBytes = This->coded_width * This->bytespp;
    result = avifImageYUVToRGB(image, &rgb);
    if (result != AVIF_RESULT_OK)
    {
        WARN("frame %u: %s\n", frame, avifResultToString(result));
        free(bits);
        return WINCODEC_ERR_BADIMAGE;
    }

    if (image->transformFlags & (AVIF_TRANSFORM_CLAP | AVIF_TRANSFORM_IROT | AVIF_TRANSFORM_IMIR))
    {
        BYTE *upright = malloc((SIZE_T)This->width * This->height * This->bytespp);
        if (!upright)
        {
            free(bits);
            return E_OUTOFMEMORY;
        }
        heif_put_upright(This, bits, rgb.rowBytes, upright);
        free(bits);
        bits = upright;
    }

    This->bits = bits;
    This->frame = frame;
    return S_OK;
}

static HRESULT CDECL heif_decoder_copy_pixels(struct decoder *iface, UINT frame,
    const WICRect *prc, UINT stride, UINT buffersize, BYTE *buffer)
{
    struct heif_decoder *This = impl_from_decoder(iface);
    HRESULT hr;

    hr = heif_unpack(This, frame);
    if (FAILED(hr))
        return hr;

    return copy_pixels(This->bytespp * 8, This->bits, This->width, This->height,
                       This->width * This->bytespp, prc, stride, buffersize, buffer);
}

static HRESULT CDECL heif_decoder_get_metadata_blocks(struct decoder *iface, UINT frame,
    UINT *count, struct decoder_block **blocks)
{
    *count = 0;
    *blocks = NULL;
    return S_OK;
}

static HRESULT CDECL heif_decoder_get_color_context(struct decoder *iface, UINT frame, UINT num,
    BYTE **data, DWORD *datasize)
{
    struct heif_decoder *This = impl_from_decoder(iface);
    const avifRWData *icc = &This->avif->image->icc;

    if (!icc->size)
        return WINCODEC_ERR_BADIMAGE;

    *data = malloc(icc->size);
    if (!*data)
        return E_OUTOFMEMORY;
    memcpy(*data, icc->data, icc->size);
    *datasize = (DWORD)icc->size;
    return S_OK;
}

static void CDECL heif_decoder_destroy(struct decoder *iface)
{
    struct heif_decoder *This = impl_from_decoder(iface);

    heif_reset(This);
    free(This);
}

static const struct decoder_funcs heif_decoder_vtable =
{
    heif_decoder_initialize,
    heif_decoder_get_frame_info,
    heif_decoder_copy_pixels,
    heif_decoder_get_metadata_blocks,
    heif_decoder_get_color_context,
    heif_decoder_destroy
};

HRESULT HeifDecoder_CreateInstance(REFIID iid, void **ppv)
{
    struct heif_decoder *This;
    struct decoder_info info;

    TRACE("(%s,%p)\n", debugstr_guid(iid), ppv);

    This = calloc(1, sizeof(*This));
    if (!This)
        return E_OUTOFMEMORY;

    This->decoder.vtable = &heif_decoder_vtable;
    info.container_format = GUID_ContainerFormatHeif;
    info.block_format = GUID_ContainerFormatHeif;
    info.clsid = CLSID_WICHeifDecoder;

    return CommonDecoder_CreateInstance(&This->decoder, &info, iid, ppv);
}
