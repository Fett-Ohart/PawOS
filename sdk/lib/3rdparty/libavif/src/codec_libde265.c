/*
 * PROJECT:     PawOS, libavif
 * LICENSE:     BSD-2-Clause, like the rest of libavif
 * PURPOSE:     Lets libavif unpack HEIC pictures with libde265, if the user has it (see pawos_extras.h)
 */

#include "avif/internal.h"

#include <string.h>

#include "pawos_extras.h"

struct avifCodecInternal
{
    void * decoder;
    avifBool hasPicture; // the first picture in the decoder's queue is in use
};

static void de265CodecDestroyInternal(avifCodec * codec)
{
    if (codec->internal->decoder) {
        g_De265.free_decoder(codec->internal->decoder);
    }
    avifFree(codec->internal);
}

// The settings of the picture (VPS, SPS, PPS) are in 'hvcC', as arrays of NAL units with a size of 16 bits each
static avifBool de265PushConfig(avifCodec * codec, const avifROData * config, uint32_t * lengthSize)
{
    const uint8_t * p = config->data;
    size_t left = config->size;
    if (!p || (left < 23)) {
        return AVIF_FALSE;
    }
    *lengthSize = (p[21] & 3) + 1;
    uint32_t arrayCount = p[22];
    p += 23;
    left -= 23;
    while (arrayCount--) {
        if (left < 3) {
            return AVIF_FALSE;
        }
        uint32_t nalCount = (p[1] << 8) | p[2];
        p += 3;
        left -= 3;
        while (nalCount--) {
            if (left < 2) {
                return AVIF_FALSE;
            }
            const uint32_t size = (p[0] << 8) | p[1];
            p += 2;
            left -= 2;
            if (size > left) {
                return AVIF_FALSE;
            }
            if (size && g_De265.push_NAL(codec->internal->decoder, p, (int)size, 0, NULL)) {
                return AVIF_FALSE;
            }
            p += size;
            left -= size;
        }
    }
    return AVIF_TRUE;
}

static avifBool de265PushSample(avifCodec * codec, const avifROData * data, uint32_t lengthSize)
{
    const uint8_t * p = data->data;
    size_t left = data->size;
    while (left > 0) {
        if (left < lengthSize) {
            return AVIF_FALSE;
        }
        uint32_t size = 0;
        for (uint32_t i = 0; i < lengthSize; ++i) {
            size = (size << 8) | p[i];
        }
        p += lengthSize;
        left -= lengthSize;
        if ((size > left) || (size > 0x7fffffff)) {
            return AVIF_FALSE;
        }
        if (size && g_De265.push_NAL(codec->internal->decoder, p, (int)size, 0, NULL)) {
            return AVIF_FALSE;
        }
        p += size;
        left -= size;
    }
    return AVIF_TRUE;
}

static avifBool de265CodecGetNextImage(struct avifCodec * codec,
                                       const avifDecodeSample * sample,
                                       avifBool alpha,
                                       avifBool * isLimitedRangeAlpha,
                                       avifImage * image)
{
    void * decoder = codec->internal->decoder;
    uint32_t lengthSize;

    // Every tile is a picture of its own
    if (codec->internal->hasPicture) {
        g_De265.release_next_picture(decoder);
        codec->internal->hasPicture = AVIF_FALSE;
    }
    g_De265.reset(decoder);

    if (!de265PushConfig(codec, &sample->hevcConfig, &lengthSize) || !de265PushSample(codec, &sample->data, lengthSize) ||
        g_De265.flush_data(decoder)) {
        avifDiagnosticsPrintf(codec->diag, "The HEVC data is damaged");
        return AVIF_FALSE;
    }

    const void * picture = NULL;
    int more = 1;
    while (more && !picture) {
        more = 0;
        const int error = g_De265.decode(decoder, &more);
        if (error) {
            avifDiagnosticsPrintf(codec->diag, "libde265 error %d", error);
            return AVIF_FALSE;
        }
        picture = g_De265.peek_next_picture(decoder);
    }
    if (!picture) {
        avifDiagnosticsPrintf(codec->diag, "There is no picture in the HEVC data");
        return AVIF_FALSE;
    }
    codec->internal->hasPicture = AVIF_TRUE;

    // Damaged pictures are shown as far as they go by libde265. libavif refuses them, and so do we.
    const int warning = g_De265.get_warning(decoder);
    if (warning) {
        avifDiagnosticsPrintf(codec->diag, "libde265 warning %d", warning);
        return AVIF_FALSE;
    }

    const int width = g_De265.get_image_width(picture, 0);
    const int height = g_De265.get_image_height(picture, 0);
    const int depth = g_De265.get_bits_per_pixel(picture, 0);
    const int chroma = g_De265.get_chroma_format(picture); // 0: gray, 1: 4:2:0, 2: 4:2:2, 3: 4:4:4
    if ((width <= 0) || (height <= 0) || ((depth != 8) && (depth != 10) && (depth != 12)) || (chroma < 0) || (chroma > 3) ||
        ((uint32_t)width > codec->imageSizeLimit / (uint32_t)height)) {
        return AVIF_FALSE;
    }
    const uint32_t bytes = (depth > 8) ? 2 : 1;
    const avifBool fullRange = g_De265.get_image_full_range_flag(picture) != 0;
    int stride;

    image->width = (uint32_t)width;
    image->height = (uint32_t)height;
    image->depth = (uint32_t)depth;

    if (alpha) {
        const uint8_t * plane = g_De265.get_image_plane(picture, 0, &stride);
        if (!plane || (stride < 0) || ((uint32_t)stride < image->width * bytes)) {
            return AVIF_FALSE;
        }
        avifImageFreePlanes(image, AVIF_PLANES_A);
        image->alphaPlane = (uint8_t *)plane;
        image->alphaRowBytes = (uint32_t)stride;
        image->imageOwnsAlphaPlane = AVIF_FALSE;
        *isLimitedRangeAlpha = !fullRange;
        return AVIF_TRUE;
    }

    static const avifPixelFormat formats[] = { AVIF_PIXEL_FORMAT_YUV400, AVIF_PIXEL_FORMAT_YUV420, AVIF_PIXEL_FORMAT_YUV422, AVIF_PIXEL_FORMAT_YUV444 };
    image->yuvFormat = formats[chroma];
    image->yuvRange = fullRange ? AVIF_RANGE_FULL : AVIF_RANGE_LIMITED;
    image->yuvChromaSamplePosition = AVIF_CHROMA_SAMPLE_POSITION_UNKNOWN;
    image->colorPrimaries = (avifColorPrimaries)g_De265.get_image_colour_primaries(picture);
    image->transferCharacteristics = (avifTransferCharacteristics)g_De265.get_image_transfer_characteristics(picture);
    image->matrixCoefficients = (avifMatrixCoefficients)g_De265.get_image_matrix_coefficients(picture);

    avifPixelFormatInfo formatInfo;
    avifGetPixelFormatInfo(image->yuvFormat, &formatInfo);
    const uint32_t chromaWidth = (image->width + formatInfo.chromaShiftX) >> formatInfo.chromaShiftX;
    const uint32_t chromaHeight = (image->height + formatInfo.chromaShiftY) >> formatInfo.chromaShiftY;

    avifImageFreePlanes(image, AVIF_PLANES_YUV);
    image->imageOwnsYUVPlanes = AVIF_FALSE;
    for (int c = 0; c < (chroma ? 3 : 1); ++c) {
        const uint8_t * plane = g_De265.get_image_plane(picture, c, &stride);
        if (!plane || (stride < 0) || ((uint32_t)stride < (c ? chromaWidth : image->width) * bytes)) {
            return AVIF_FALSE;
        }
        if (c && ((g_De265.get_bits_per_pixel(picture, c) != depth) || ((uint32_t)g_De265.get_image_width(picture, c) < chromaWidth) ||
                  ((uint32_t)g_De265.get_image_height(picture, c) < chromaHeight))) {
            return AVIF_FALSE;
        }
        image->yuvPlanes[c] = (uint8_t *)plane;
        image->yuvRowBytes[c] = (uint32_t)stride;
    }
    return AVIF_TRUE;
}

const char * avifCodecVersionDe265(void)
{
    return "";
}

avifCodec * avifCodecCreateDe265(void)
{
    if (!PawExtras_HaveDe265()) {
        return NULL;
    }
    avifCodec * codec = (avifCodec *)avifAlloc(sizeof(avifCodec));
    if (codec == NULL) {
        return NULL;
    }
    memset(codec, 0, sizeof(struct avifCodec));
    codec->getNextImage = de265CodecGetNextImage;
    codec->destroyInternal = de265CodecDestroyInternal;
    codec->internal = (struct avifCodecInternal *)avifAlloc(sizeof(struct avifCodecInternal));
    if (codec->internal == NULL) {
        avifFree(codec);
        return NULL;
    }
    memset(codec->internal, 0, sizeof(struct avifCodecInternal));
    codec->internal->decoder = g_De265.new_decoder();
    if (codec->internal->decoder == NULL) {
        avifFree(codec->internal);
        avifFree(codec);
        return NULL;
    }
    return codec;
}
