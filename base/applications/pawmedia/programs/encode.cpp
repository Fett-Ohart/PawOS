/*
 * PROJECT:     Pawparazzi, PawOS's screenshots and recordings
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Turns pictures into H.264 (Cisco's library) or VP8 (libvpx)
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "precomp.h"
#include "record.h"
#include "cisco.h"
#include <wels/codec_api.h>
#include <vpx/vp8cx.h>
#include <vpx/vpx_encoder.h>

static INT Cores()
{
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    return max(1, (INT)si.dwNumberOfProcessors);
}

static BOOL Fill(AVPacket *pkt, const void *data, int size, BOOL key, int64_t time)
{
    if (av_new_packet(pkt, size) < 0)
        return FALSE;
    CopyMemory(pkt->data, data, size);
    pkt->pts = pkt->dts = time;
    if (key)
        pkt->flags |= AV_PKT_FLAG_KEY;
    return TRUE;
}

/***** H.264: Cisco pays the patent fee for its own copy of the library, see cisco.cpp *****/

struct CH264Encoder : CVideoEncoder
{
    HMODULE Library = NULL;
    ISVCEncoder *Encoder = NULL;
    void (*Destroy)(ISVCEncoder *) = NULL;
    INT Left = 0, Every = 0;

    ~CH264Encoder()
    {
        if (Encoder)
        {
            Encoder->Uninitialize();
            Destroy(Encoder);
        }
        if (Library)
            FreeLibrary(Library);
    }

    BOOL Load()
    {
        Library = Cisco_Load();
        if (!Library)
            return FALSE;
        int (*create)(ISVCEncoder **) = (int (*)(ISVCEncoder **))(void *)GetProcAddress(Library, "WelsCreateSVCEncoder");
        Destroy = (void (*)(ISVCEncoder *))(void *)GetProcAddress(Library, "WelsDestroySVCEncoder");
        return create && Destroy && !create(&Encoder) && Encoder;
    }

    BOOL Open(INT cx, INT cy, INT rate, AVCodecParameters *par) override
    {
        SEncParamExt p;
        INT threads = min(4, max(1, Cores() - 1));
        int quiet = WELS_LOG_QUIET, format = videoFormatI420;
        Encoder->SetOption(ENCODER_OPTION_TRACE_LEVEL, &quiet);
        if (Encoder->GetDefaultParams(&p))
            return FALSE;
        p.iUsageType = CAMERA_VIDEO_REAL_TIME;
        p.iPicWidth = cx;
        p.iPicHeight = cy;
        p.fMaxFrameRate = (float)rate;
        p.iRCMode = RC_OFF_MODE;            /* the same quality all the time, as big as that needs to be */
        p.iTargetBitrate = 20000000;
        p.iMaxBitrate = UNSPECIFIED_BIT_RATE;
        p.bEnableFrameSkip = false;
        p.iComplexityMode = LOW_COMPLEXITY;
        p.uiIntraPeriod = 0;                /* Encode() asks for whole pictures */
        p.iNumRefFrame = 1;
        p.eSpsPpsIdStrategy = CONSTANT_ID;
        p.iEntropyCodingModeFlag = 0;
        p.iMultipleThreadIdc = (unsigned short)threads;
        p.iLoopFilterDisableIdc = threads > 1 ? 2 : 0;
        p.bEnableSceneChangeDetect = true;
        p.bEnableBackgroundDetection = false;
        p.bEnableAdaptiveQuant = false;
        SSpatialLayerConfig &layer = p.sSpatialLayers[0];
        layer.iVideoWidth = cx;
        layer.iVideoHeight = cy;
        layer.fFrameRate = (float)rate;
        layer.iSpatialBitrate = p.iTargetBitrate;
        layer.iMaxSpatialBitrate = UNSPECIFIED_BIT_RATE;
        layer.uiProfileIdc = PRO_BASELINE;
        layer.iDLayerQp = 24;
        layer.sSliceArgument.uiSliceMode = threads > 1 ? SM_FIXEDSLCNUM_SLICE : SM_SINGLE_SLICE;
        layer.sSliceArgument.uiSliceNum = threads;
        layer.bVideoSignalTypePresent = true;
        layer.uiVideoFormat = 5;
        layer.bFullRange = false;
        layer.bColorDescriptionPresent = true;
        layer.uiColorPrimaries = layer.uiTransferCharacteristics = layer.uiColorMatrix = 1;     /* BT.709 */
        SFrameBSInfo info;
        ZeroMemory(&info, sizeof(info));
        if (Encoder->InitializeExt(&p) || Encoder->SetOption(ENCODER_OPTION_DATAFORMAT, &format) || Encoder->EncodeParameterSets(&info))
            return FALSE;

        std::string head;
        Collect(info, head);
        par->codec_type = AVMEDIA_TYPE_VIDEO;
        par->codec_id = AV_CODEC_ID_H264;
        par->format = AV_PIX_FMT_YUV420P;
        par->width = cx;
        par->height = cy;
        par->color_range = AVCOL_RANGE_MPEG;
        par->color_primaries = AVCOL_PRI_BT709;
        par->color_trc = AVCOL_TRC_BT709;
        par->color_space = AVCOL_SPC_BT709;
        par->extradata = (uint8_t *)av_mallocz(head.size() + AV_INPUT_BUFFER_PADDING_SIZE);
        if (!par->extradata || head.empty())
            return FALSE;
        CopyMemory(par->extradata, head.data(), head.size());
        par->extradata_size = (int)head.size();
        Every = rate * 2;
        return TRUE;
    }

    static void Collect(const SFrameBSInfo &info, std::string &out)
    {
        for (INT i = 0; i < info.iLayerNum; i++)
        {
            const SLayerBSInfo &layer = info.sLayerInfo[i];
            int size = 0;
            for (INT n = 0; n < layer.iNalCount; n++)
                size += layer.pNalLengthInByte[n];
            out.append((const char *)layer.pBsBuf, size);
        }
    }

    BOOL Encode(AVFrame *frame, int64_t time, AVPacket *pkt) override
    {
        SSourcePicture pic;
        SFrameBSInfo info;
        ZeroMemory(&pic, sizeof(pic));
        ZeroMemory(&info, sizeof(info));
        pic.iColorFormat = videoFormatI420;
        pic.iPicWidth = frame->width;
        pic.iPicHeight = frame->height;
        pic.uiTimeStamp = time;
        for (INT i = 0; i < 3; i++)
        {
            pic.iStride[i] = frame->linesize[i];
            pic.pData[i] = frame->data[i];
        }
        if (!Left--)
        {
            Encoder->ForceIntraFrame(true);
            Left = Every - 1;
        }
        if (Encoder->EncodeFrame(&pic, &info))
            return FALSE;
        if (info.eFrameType == videoFrameTypeSkip || info.eFrameType == videoFrameTypeInvalid)
            return TRUE;
        std::string data;
        Collect(info, data);
        return Fill(pkt, data.data(), (int)data.size(), info.eFrameType == videoFrameTypeIDR, time);
    }
};

CVideoEncoder *MakeH264Encoder()
{
    CH264Encoder *encoder = new CH264Encoder;
    if (encoder->Load())
        return encoder;
    delete encoder;
    return NULL;
}

/***** VP8: free for everybody, and part of PawOS *****/

struct CVp8Encoder : CVideoEncoder
{
    vpx_codec_ctx_t Codec;
    BOOL Ready = FALSE;
    INT Rate = 30;
    int64_t Before = -1;

    ~CVp8Encoder()
    {
        if (Ready)
            vpx_codec_destroy(&Codec);
    }

    BOOL Open(INT cx, INT cy, INT rate, AVCodecParameters *par) override
    {
        vpx_codec_enc_cfg_t cfg;
        if (vpx_codec_enc_config_default(vpx_codec_vp8_cx(), &cfg, 0))
            return FALSE;
        Rate = rate;
        cfg.g_w = cx;
        cfg.g_h = cy;
        cfg.g_timebase.num = 1;
        cfg.g_timebase.den = 1000;
        cfg.g_threads = min(4, max(1, Cores() - 1));
        cfg.g_lag_in_frames = 0;
        cfg.rc_end_usage = VPX_VBR;
        cfg.rc_target_bitrate = (unsigned)min((int64_t)40000, (int64_t)cx * cy * rate / 6000);     /* 1080p, 30: 10 Mbit */
        cfg.rc_min_quantizer = 4;
        cfg.rc_max_quantizer = 36;      /* rather a bigger file than unreadable letters */
        cfg.rc_dropframe_thresh = 0;
        cfg.kf_mode = VPX_KF_AUTO;
        cfg.kf_max_dist = rate * 3;
        if (vpx_codec_enc_init(&Codec, vpx_codec_vp8_cx(), &cfg, 0))
            return FALSE;
        Ready = TRUE;
        vpx_codec_control(&Codec, VP8E_SET_CPUUSED, -12);
        vpx_codec_control(&Codec, VP8E_SET_STATIC_THRESHOLD, 100);
        vpx_codec_control(&Codec, VP8E_SET_TOKEN_PARTITIONS, 2);
        vpx_codec_control(&Codec, VP8E_SET_SCREEN_CONTENT_MODE, 1);
        par->codec_type = AVMEDIA_TYPE_VIDEO;
        par->codec_id = AV_CODEC_ID_VP8;
        par->format = AV_PIX_FMT_YUV420P;
        par->width = cx;
        par->height = cy;
        par->color_range = AVCOL_RANGE_MPEG;
        par->color_space = AVCOL_SPC_SMPTE170M;
        return TRUE;
    }

    BOOL Encode(AVFrame *frame, int64_t time, AVPacket *pkt) override
    {
        vpx_image_t image;
        if (!vpx_img_wrap(&image, VPX_IMG_FMT_I420, frame->width, frame->height, 1, frame->data[0]))
            return FALSE;
        for (INT i = 0; i < 3; i++)
        {
            image.planes[i] = frame->data[i];
            image.stride[i] = frame->linesize[i];
        }
        /* after a still moment the encoder must not think it may spend the whole time's worth of bits */
        unsigned long length = 1000 / Rate;
        if (time <= Before)
            time = Before + 1;
        Before = time;
        if (vpx_codec_encode(&Codec, &image, time, length, 0, VPX_DL_REALTIME))
            return FALSE;
        vpx_codec_iter_t iter = NULL;
        while (const vpx_codec_cx_pkt_t *got = vpx_codec_get_cx_data(&Codec, &iter))
        {
            if (got->kind == VPX_CODEC_CX_FRAME_PKT && !pkt->data)
                return Fill(pkt, got->data.frame.buf, (int)got->data.frame.sz, (got->data.frame.flags & VPX_FRAME_IS_KEY) != 0, time);
        }
        return TRUE;
    }
};

CVideoEncoder *MakeVp8Encoder()
{
    return new CVp8Encoder;
}
