/*
 * PROJECT:     PawOS Player
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     H.264 pictures through Cisco's OpenH264 library
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * H.264 is patented until about 2030. Cisco pays the fee for everybody who gets the library from Cisco itself, so it is
 * not on the PawOS disc: cisco.cpp fetches it once, when the first video needs it.
 */

#include "precomp.h"
#include "engine.h"
#include "cisco.h"
#include <wels/codec_api.h>

typedef long (*CREATE_DECODER)(ISVCDecoder **);
typedef void (*DESTROY_DECODER)(ISVCDecoder *);

struct CH264 : CVideoDecoder
{
    HMODULE Library;
    ISVCDecoder *Decoder;
    DESTROY_DECODER Destroy;
    AVBSFContext *Filter;
    AVCodecParameters *Par;
    AVPacket *Pkt;
    std::deque<AVFrame *> Out;
    BOOL Ended;

    CH264() : Library(NULL), Decoder(NULL), Destroy(NULL), Filter(NULL), Par(NULL), Pkt(av_packet_alloc()), Ended(FALSE) {}
    ~CH264()
    {
        Clear();
        if (Decoder)
        {
            Decoder->Uninitialize();
            Destroy(Decoder);
        }
        av_bsf_free(&Filter);
        avcodec_parameters_free(&Par);
        av_packet_free(&Pkt);
        if (Library)
            FreeLibrary(Library);
    }

    BOOL Begin()
    {
        SDecodingParam param;
        ZeroMemory(&param, sizeof(param));
        param.eEcActiveIdc = ERROR_CON_SLICE_MV_COPY_CROSS_IDR_FREEZE_RES_CHANGE;
        param.sVideoProperty.eVideoBsType = VIDEO_BITSTREAM_AVC;
        param.uiTargetDqLayer = 0xFF;
        return Decoder->Initialize(&param) == 0;
    }

    BOOL Open(AVStream *stream)
    {
        const AVBitStreamFilter *filter = av_bsf_get_by_name("h264_mp4toannexb");
        Library = Cisco_Load();
        if (!Library || !filter || !Pkt)
            return FALSE;
        CREATE_DECODER create = (CREATE_DECODER)(void *)GetProcAddress(Library, "WelsCreateDecoder");
        Destroy = (DESTROY_DECODER)(void *)GetProcAddress(Library, "WelsDestroyDecoder");
        if (!create || !Destroy || create(&Decoder) || !Decoder || !Begin())
            return FALSE;
        Par = avcodec_parameters_alloc();
        if (!Par || avcodec_parameters_copy(Par, stream->codecpar) < 0 || av_bsf_alloc(filter, &Filter) < 0 ||
            avcodec_parameters_copy(Filter->par_in, stream->codecpar) < 0)
            return FALSE;
        Filter->time_base_in = stream->time_base;
        return av_bsf_init(Filter) >= 0;
    }

    void Clear()
    {
        for (size_t i = 0; i < Out.size(); i++)
            av_frame_free(&Out[i]);
        Out.clear();
    }

    /* The library's picture only stays valid until the next call */
    void Take(unsigned char *const *planes, const SBufferInfo &info)
    {
        if (info.iBufferStatus != 1 || !planes[0])
            return;
        AVFrame *frame = av_frame_alloc();
        if (!frame)
            return;
        frame->format = AV_PIX_FMT_YUV420P;
        frame->width = info.UsrData.sSystemBuffer.iWidth;
        frame->height = info.UsrData.sSystemBuffer.iHeight;
        if (frame->width <= 0 || frame->height <= 0 || av_frame_get_buffer(frame, 0) < 0)
        {
            av_frame_free(&frame);
            return;
        }
        for (INT p = 0; p < 3; p++)
        {
            INT stride = info.UsrData.sSystemBuffer.iStride[p ? 1 : 0], w = p ? (frame->width + 1) / 2 : frame->width;
            for (INT y = 0; y < (p ? (frame->height + 1) / 2 : frame->height); y++)
                CopyMemory(frame->data[p] + (size_t)y * frame->linesize[p], planes[p] + (size_t)y * stride, w);
        }
        frame->pts = frame->best_effort_timestamp = (int64_t)info.uiOutYuvTimeStamp;
        frame->colorspace = Par->color_space;
        frame->color_range = Par->color_range;
        Out.push_back(frame);
    }

    void Decode(const AVPacket *pkt)
    {
        unsigned char *planes[3] = { };
        SBufferInfo info;
        ZeroMemory(&info, sizeof(info));
        int64_t time = pkt->pts != AV_NOPTS_VALUE ? pkt->pts : pkt->dts;
        info.uiInBsTimeStamp = (unsigned long long)time;
        Decoder->DecodeFrameNoDelay(pkt->data, pkt->size, planes, &info);
        Take(planes, info);
    }

    void Drain()
    {
        int left = 0, end = 1;
        Decoder->SetOption(DECODER_OPTION_END_OF_STREAM, &end);
        Decoder->GetOption(DECODER_OPTION_NUM_OF_FRAMES_REMAINING_IN_BUFFER, &left);
        for (; left > 0; left--)
        {
            unsigned char *planes[3] = { };
            SBufferInfo info;
            ZeroMemory(&info, sizeof(info));
            Decoder->FlushFrame(planes, &info);
            Take(planes, info);
        }
    }

    int Send(const AVPacket *pkt)
    {
        if (!pkt)
        {
            if (!Ended)
                Drain();
            Ended = TRUE;
            return 0;
        }
        Ended = FALSE;
        AVPacket *copy = av_packet_clone(pkt);
        if (copy && av_bsf_send_packet(Filter, copy) >= 0)
        {
            while (av_bsf_receive_packet(Filter, Pkt) >= 0)
            {
                Decode(Pkt);
                av_packet_unref(Pkt);
            }
        }
        av_packet_free(&copy);
        return 0;
    }

    int Receive(AVFrame *frame)
    {
        if (Out.empty())
            return Ended ? AVERROR_EOF : AVERROR(EAGAIN);
        av_frame_move_ref(frame, Out.front());
        av_frame_free(&Out.front());
        Out.pop_front();
        return 0;
    }

    void Flush()
    {
        /* starting over is the only way to make the library forget pictures it still holds */
        Clear();
        Ended = FALSE;
        av_bsf_flush(Filter);
        Decoder->Uninitialize();
        Begin();
    }
};

CVideoDecoder *MakeH264Decoder(AVStream *stream)
{
    CH264 *decoder = new CH264;
    if (decoder->Open(stream))
        return decoder;
    delete decoder;
    return NULL;
}
