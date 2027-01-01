/*
 * PROJECT:     PawOS Player
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Plays one file: reads it, decodes it, keeps sound and picture together
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Four threads: one reads the file into two queues of packets, one decodes and plays the sound, one decodes pictures a
 * little ahead of time, one puts each picture up when it is due. The sound card is the clock. Without sound it is the
 * PC's own.
 */

#include "precomp.h"
#include "engine.h"
#include "extras.h"

#define RATE            48000
#define BLOCK           1440        /* 30 ms */
#define BLOCKS          8
#define AHEAD           4           /* pictures */
#define MAX_BYTES       (24 * 1024 * 1024)
#define MAX_BYTES_ALONE (96 * 1024 * 1024)
#define NO_TIME         -1.0

static std::wstring Wide(const char *text)
{
    WCHAR wide[512];
    if (!text || !MultiByteToWideChar(CP_UTF8, 0, text, -1, wide, _countof(wide)))
        return L"";
    return wide;
}

static std::wstring Tag(AVFormatContext *format, AVStream *stream, const char *name)
{
    AVDictionaryEntry *entry = av_dict_get(format->metadata, name, NULL, 0);
    if (!entry && stream)
        entry = av_dict_get(stream->metadata, name, NULL, 0);
    return entry ? Wide(entry->value) : L"";
}

/***** the decoders that are built in *****/

struct CBuiltIn : CVideoDecoder
{
    AVCodecContext *Codec;
    ~CBuiltIn() { avcodec_free_context(&Codec); }
    int Send(const AVPacket *pkt) { return avcodec_send_packet(Codec, pkt); }
    int Receive(AVFrame *frame) { return avcodec_receive_frame(Codec, frame); }
    void Flush() { avcodec_flush_buffers(Codec); }
};

static AVCodecContext *OpenCodec(AVStream *stream, int threads)
{
    if (stream->codecpar->codec_id == AV_CODEC_ID_AV1 && !Av1_Load())
        return NULL;
    const AVCodec *codec = avcodec_find_decoder(stream->codecpar->codec_id);
    AVCodecContext *context = codec ? avcodec_alloc_context3(codec) : NULL;
    if (!context)
        return NULL;
    context->thread_count = threads;
    context->pkt_timebase = stream->time_base;
    if (avcodec_parameters_to_context(context, stream->codecpar) < 0 || avcodec_open2(context, codec, NULL) < 0)
        avcodec_free_context(&context);
    return context;
}

/***** opening and closing *****/

CMedia::CMedia(HWND hwnd, INT id) : m_hwnd(hwnd), m_cThreads(0), m_Quit(FALSE), m_Format(NULL), m_AudioCodec(NULL),
    m_Video(NULL), m_AudioIndex(-1), m_VideoIndex(-1), m_Bytes(0), m_Serial(0), m_SeekTo(NO_TIME), m_Target(0), m_Eof(FALSE),
    m_VideoDone(TRUE), m_ShowNext(TRUE), m_EndSent(FALSE), m_cxWanted(0), m_cyWanted(0), m_hwo(NULL), m_AudioDone(TRUE),
    m_HasBase(FALSE), m_AudioBase(0), m_AudioSerial(0), m_Paused(FALSE), m_Volume(256), m_WallBase(0), m_WallTick(0),
    Id(id), HasVideo(FALSE), HasAudio(FALSE), Duration(0), cxVideo(0), cyVideo(0), Turn(0), PixelShape(1), Cover(NULL), NeedsExtras(FALSE)
{
    ZeroMemory(&m_Shown, sizeof(m_Shown));
    InitializeCriticalSection(&m_Lock);
    InitializeConditionVariable(&m_Changed);
    m_BufferDone = CreateEventW(NULL, FALSE, FALSE, NULL);
}

CMedia::~CMedia()
{
    EnterCriticalSection(&m_Lock);
    m_Quit = TRUE;
    WakeAllConditionVariable(&m_Changed);
    LeaveCriticalSection(&m_Lock);
    SetEvent(m_BufferDone);
    for (INT i = 0; i < m_cThreads; i++)
    {
        WaitForSingleObject(m_Threads[i], INFINITE);
        CloseHandle(m_Threads[i]);
    }
    DropQueue(m_AudioQueue);
    DropQueue(m_VideoQueue);
    DropPictures();
    if (m_Shown.hbm)
        DeleteObject(m_Shown.hbm);
    delete m_Video;
    avcodec_free_context(&m_AudioCodec);
    avformat_close_input(&m_Format);
    av_frame_free(&Cover);
    CloseHandle(m_BufferDone);
    DeleteCriticalSection(&m_Lock);
}

void CMedia::Start(LPTHREAD_START_ROUTINE entry)
{
    HANDLE hThread = CreateThread(NULL, 0, entry, this, 0, NULL);
    if (hThread)
        m_Threads[m_cThreads++] = hThread;
}

void CMedia::DropQueue(std::deque<CPacket> &queue)
{
    for (size_t i = 0; i < queue.size(); i++)
    {
        if (queue[i].Pkt)
            m_Bytes -= queue[i].Pkt->size;
        av_packet_free(&queue[i].Pkt);
    }
    queue.clear();
}

void CMedia::DropPictures()
{
    for (size_t i = 0; i < m_Ready.size(); i++)
        DeleteObject(m_Ready[i].hbm);
    m_Ready.clear();
}

/* Songs carry their cover as a "video" of one picture */
static AVFrame *DecodeCover(AVStream *stream)
{
    AVCodecContext *context = OpenCodec(stream, 1);
    AVFrame *frame = av_frame_alloc();
    if (context && frame && avcodec_send_packet(context, &stream->attached_pic) >= 0)
    {
        avcodec_send_packet(context, NULL);
        if (avcodec_receive_frame(context, frame) < 0)
            av_frame_free(&frame);
    }
    else
    {
        av_frame_free(&frame);
    }
    avcodec_free_context(&context);
    return frame;
}

MediaResult CMedia::Open(LPCWSTR path)
{
    char name[MAX_PATH * 8] = "file:";
    if (!WideCharToMultiByte(CP_UTF8, 0, path, -1, name + 5, sizeof(name) - 5, NULL, NULL) ||
        avformat_open_input(&m_Format, name, NULL, NULL) < 0)
        return MEDIA_BROKEN;
    for (unsigned i = 0; i < m_Format->nb_streams; i++)
    {
        if (m_Format->streams[i]->codecpar->codec_id == AV_CODEC_ID_AV1)
            Av1_Load();
    }
    if (avformat_find_stream_info(m_Format, NULL) < 0)
        return MEDIA_BROKEN;

    if (m_Format->duration > 0)
        Duration = m_Format->duration / (double)AV_TIME_BASE;
    for (unsigned i = 0; i < m_Format->nb_streams; i++)
    {
        AVStream *stream = m_Format->streams[i];
        if (stream->disposition & AV_DISPOSITION_ATTACHED_PIC)
        {
            if (!Cover)
                Cover = DecodeCover(stream);
        }
        stream->discard = AVDISCARD_ALL;
    }
    int audio = av_find_best_stream(m_Format, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
    int video = av_find_best_stream(m_Format, AVMEDIA_TYPE_VIDEO, -1, audio, NULL, 0);
    if (video >= 0 && (m_Format->streams[video]->disposition & AV_DISPOSITION_ATTACHED_PIC))
        video = -1;
    Title = Tag(m_Format, audio >= 0 ? m_Format->streams[audio] : NULL, "title");
    Artist = Tag(m_Format, audio >= 0 ? m_Format->streams[audio] : NULL, "artist");
    Album = Tag(m_Format, audio >= 0 ? m_Format->streams[audio] : NULL, "album");

    if (video >= 0)
    {
        AVStream *stream = m_Format->streams[video];
        AVCodecParameters *par = stream->codecpar;
        AVCodecContext *context = OpenCodec(stream, 0);
        if (context)
        {
            CBuiltIn *decoder = new CBuiltIn;
            decoder->Codec = context;
            m_Video = decoder;
        }
        else if (par->codec_id == AV_CODEC_ID_H264)
        {
            m_Video = MakeH264Decoder(stream);
            if (!m_Video)
                return MEDIA_NEEDS_H264;
        }
        if (m_Video && par->width > 0 && par->height > 0)
        {
            AVRational shape = av_guess_sample_aspect_ratio(m_Format, stream, NULL);
            PixelShape = shape.num > 0 && shape.den > 0 ? av_q2d(shape) : 1;
            if (PixelShape < 0.1 || PixelShape > 10)
                PixelShape = 1;
            /* phones say which way is up instead of turning the picture */
            const AVPacketSideData *side = av_packet_side_data_get(par->coded_side_data, par->nb_coded_side_data,
                                                                   AV_PKT_DATA_DISPLAYMATRIX);
            if (side && side->size >= 9 * sizeof(int32_t))
            {
                double angle = av_display_rotation_get((const int32_t *)side->data);
                if (angle == angle)
                    Turn = ((INT)floor(-angle / 90 + 0.5) % 4 + 4) % 4;
            }
            cxVideo = max(1, (INT)(par->width * PixelShape + 0.5));
            cyVideo = par->height;
            if (Turn & 1)
            {
                INT cx = cxVideo;
                cxVideo = cyVideo;
                cyVideo = cx;
            }
            m_VideoIndex = video;
            HasVideo = TRUE;
        }
        else
        {
            const AVCodecDescriptor *about = avcodec_descriptor_get(par->codec_id);
            Missing = about ? Wide(about->long_name) : L"?";
            NeedsExtras = par->codec_id == AV_CODEC_ID_AV1 && !Av1_Load();
        }
    }
    if (audio >= 0)
    {
        m_AudioCodec = OpenCodec(m_Format->streams[audio], 1);
        if (m_AudioCodec)
        {
            m_AudioIndex = audio;
            HasAudio = TRUE;
        }
        else if (Missing.empty())
        {
            const AVCodecDescriptor *about = avcodec_descriptor_get(m_Format->streams[audio]->codecpar->codec_id);
            Missing = about ? Wide(about->long_name) : L"?";
        }
    }
    if (!HasVideo && !HasAudio)
        return Missing.empty() ? MEDIA_NOTHING : MEDIA_NO_DECODER;

    if (HasVideo)
        m_Format->streams[m_VideoIndex]->discard = AVDISCARD_DEFAULT;
    if (HasAudio)
        m_Format->streams[m_AudioIndex]->discard = AVDISCARD_DEFAULT;
    m_VideoDone = !HasVideo;
    m_AudioDone = !HasAudio;
    m_WallTick = GetTickCount64();
    return MEDIA_OK;
}

/***** time *****/

double CMedia::Clock()
{
    if (!m_AudioDone)
    {
        MMTIME time;
        time.wType = TIME_SAMPLES;
        if (!m_HasBase || !m_hwo || waveOutGetPosition(m_hwo, &time, sizeof(time)) != MMSYSERR_NOERROR)
            return m_Target;
        DWORD samples = time.wType == TIME_BYTES ? time.u.cb / 4 :
                        time.wType == TIME_MS ? MulDiv(time.u.ms, RATE, 1000) : time.u.sample;
        return m_AudioBase + samples / (double)RATE;
    }
    if (m_Paused)
        return m_WallBase;
    return m_WallBase + (GetTickCount64() - m_WallTick) / 1000.0;
}

/* No sound (any more): from here on the PC's own clock counts. With the lock held */
void CMedia::AudioEnds()
{
    if (m_AudioDone)
        return;
    double now = Clock();
    m_AudioDone = TRUE;
    m_WallBase = now;
    m_WallTick = GetTickCount64();
    WakeAllConditionVariable(&m_Changed);
}

double CMedia::Position()
{
    EnterCriticalSection(&m_Lock);
    double now = m_SeekTo >= 0 ? m_SeekTo : max(Clock(), 0.0);
    LeaveCriticalSection(&m_Lock);
    return Duration > 0 ? min(now, Duration) : now;
}

void CMedia::SetPaused(BOOL paused)
{
    EnterCriticalSection(&m_Lock);
    if (paused != m_Paused)
    {
        if (m_AudioDone)
        {
            m_WallBase = Clock();
            m_WallTick = GetTickCount64();
        }
        m_Paused = paused;
        if (m_hwo)
        {
            if (paused)
                waveOutPause(m_hwo);
            else
                waveOutRestart(m_hwo);
        }
        WakeAllConditionVariable(&m_Changed);
    }
    LeaveCriticalSection(&m_Lock);
    if (!m_cThreads && !paused)
    {
        Start(ReadEntry);
        if (HasAudio)
            Start(AudioEntry);
        if (HasVideo)
            Start(VideoEntry);
        Start(PresentEntry);
    }
}

void CMedia::Seek(double seconds)
{
    if (Duration > 0)
        seconds = min(seconds, max(0.0, Duration - 0.2));
    EnterCriticalSection(&m_Lock);
    m_SeekTo = max(0.0, seconds);
    WakeAllConditionVariable(&m_Changed);
    LeaveCriticalSection(&m_Lock);
    SetEvent(m_BufferDone);
}

/***** reading *****/

void CMedia::Read()
{
    double start = m_Format->start_time != AV_NOPTS_VALUE ? m_Format->start_time / (double)AV_TIME_BASE : 0;
    DWORD hungry = 0;
    for (;;)
    {
        EnterCriticalSection(&m_Lock);
        double seek = NO_TIME;
        while (!m_Quit)
        {
            seek = m_SeekTo;
            if (seek >= 0)
                break;
            BOOL full = m_Bytes > MAX_BYTES ||
                        ((!HasAudio || m_AudioQueue.size() > 200) && (!HasVideo || m_VideoQueue.size() > 200));
            /* one of the two is starving: some files keep sound and picture far apart */
            if (full && m_Bytes < MAX_BYTES_ALONE &&
                ((!m_AudioDone && m_AudioQueue.empty()) || (HasVideo && m_VideoQueue.empty())))
                full = FALSE;
            if (m_Bytes >= MAX_BYTES_ALONE && !m_AudioDone && m_AudioQueue.empty() && ++hungry > 10)
                AudioEnds();
            if (!m_Eof && !full)
                break;
            WaitChanged(100);
        }
        if (m_Quit)
        {
            LeaveCriticalSection(&m_Lock);
            return;
        }
        LeaveCriticalSection(&m_Lock);

        if (seek >= 0)
        {
            avformat_seek_file(m_Format, -1, INT64_MIN, (int64_t)((seek + start) * AV_TIME_BASE),
                               (int64_t)((seek + start) * AV_TIME_BASE), 0);
            EnterCriticalSection(&m_Lock);
            DropQueue(m_AudioQueue);
            DropQueue(m_VideoQueue);
            DropPictures();
            m_Serial++;
            if (m_SeekTo == seek)
                m_SeekTo = NO_TIME;
            m_Target = m_WallBase = seek;
            m_WallTick = GetTickCount64();
            m_HasBase = FALSE;
            m_Eof = m_EndSent = FALSE;
            m_AudioDone = !HasAudio;
            m_VideoDone = !HasVideo;
            m_ShowNext = TRUE;
            WakeAllConditionVariable(&m_Changed);
            LeaveCriticalSection(&m_Lock);
            SetEvent(m_BufferDone);
            continue;
        }

        AVPacket *pkt = av_packet_alloc();
        int error = pkt ? av_read_frame(m_Format, pkt) : AVERROR(ENOMEM);
        EnterCriticalSection(&m_Lock);
        CPacket item = { pkt, m_Serial };
        if (error < 0)
        {
            av_packet_free(&item.Pkt);
            if (error != AVERROR(EAGAIN))
            {
                m_Eof = TRUE;
                m_AudioQueue.push_back(item);
                m_VideoQueue.push_back(item);
            }
        }
        else if (pkt->stream_index == m_AudioIndex || pkt->stream_index == m_VideoIndex)
        {
            /* times count from the start of the file */
            int64_t shift = (int64_t)(start / av_q2d(m_Format->streams[pkt->stream_index]->time_base));
            if (pkt->pts != AV_NOPTS_VALUE)
                pkt->pts -= shift;
            if (pkt->dts != AV_NOPTS_VALUE)
                pkt->dts -= shift;
            m_Bytes += pkt->size;
            (pkt->stream_index == m_AudioIndex ? m_AudioQueue : m_VideoQueue).push_back(item);
        }
        else
        {
            av_packet_free(&item.Pkt);
        }
        WakeAllConditionVariable(&m_Changed);
        LeaveCriticalSection(&m_Lock);
    }
}

/***** sound *****/

struct CBlocks
{
    WAVEHDR Head[BLOCKS];
    short Data[BLOCKS][BLOCK * 2];
    INT Next;
};

static CBlocks *MakeBlocks(HWAVEOUT hwo)
{
    CBlocks *blocks = (CBlocks *)calloc(1, sizeof(CBlocks));
    for (INT i = 0; blocks && i < BLOCKS; i++)
    {
        blocks->Head[i].lpData = (LPSTR)blocks->Data[i];
        blocks->Head[i].dwBufferLength = sizeof(blocks->Data[i]);
        waveOutPrepareHeader(hwo, &blocks->Head[i], sizeof(WAVEHDR));
    }
    return blocks;
}

void CMedia::Audio()
{
    WAVEFORMATEX format = { WAVE_FORMAT_PCM, 2, RATE, RATE * 4, 4, 16, 0 };
    HWAVEOUT hwo = NULL;
    if (waveOutOpen(&hwo, WAVE_MAPPER, &format, (DWORD_PTR)m_BufferDone, 0, CALLBACK_EVENT) != MMSYSERR_NOERROR)
        hwo = NULL;
    CBlocks *blocks = hwo ? MakeBlocks(hwo) : NULL;
    AVFrame *frame = av_frame_alloc();
    SwrContext *swr = NULL;
    AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO, had = { };
    int rate = 0, shape = -1, serial = 0, filled = 0;
    double at = 0;
    BOOL quit = FALSE;

    EnterCriticalSection(&m_Lock);
    if (blocks)
    {
        m_hwo = hwo;
        if (m_Paused)
            waveOutPause(hwo);
    }
    else
    {
        m_NoCard = TRUE;
        AudioEnds();    /* no sound card: the picture goes on by itself */
    }
    LeaveCriticalSection(&m_Lock);

    while (!quit)
    {
        EnterCriticalSection(&m_Lock);
        while (!m_Quit && m_AudioQueue.empty())
            WaitChanged(100);
        if (m_Quit)
        {
            LeaveCriticalSection(&m_Lock);
            break;
        }
        CPacket item = m_AudioQueue.front();
        m_AudioQueue.pop_front();
        if (item.Pkt)
            m_Bytes -= item.Pkt->size;
        double target = m_Target;
        WakeAllConditionVariable(&m_Changed);
        LeaveCriticalSection(&m_Lock);

        if (item.Serial != serial)
        {
            serial = item.Serial;
            avcodec_flush_buffers(m_AudioCodec);
            swr_free(&swr);
            filled = 0;
            if (blocks)
            {
                waveOutReset(hwo);
                EnterCriticalSection(&m_Lock);
                if (m_Paused)
                    waveOutPause(hwo);
                LeaveCriticalSection(&m_Lock);
            }
        }
        if (!blocks)
        {
            /* read on, or the queue would fill up */
            av_packet_free(&item.Pkt);
            EnterCriticalSection(&m_Lock);
            if (serial == m_Serial)
                AudioEnds();
            LeaveCriticalSection(&m_Lock);
            continue;
        }

        BOOL last = !item.Pkt, stale = FALSE;
        avcodec_send_packet(m_AudioCodec, item.Pkt);
        av_packet_free(&item.Pkt);
        for (;;)
        {
            int got = stale ? AVERROR(EAGAIN) : avcodec_receive_frame(m_AudioCodec, frame);
            if (got < 0 && !(last && !stale && filled))
                break;
            short *out = NULL;
            int count = 0;
            if (got >= 0)
            {
                if (!swr || rate != frame->sample_rate || shape != frame->format || av_channel_layout_compare(&had, &frame->ch_layout))
                {
                    AVChannelLayout in = { };
                    if (frame->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC)
                        av_channel_layout_default(&in, frame->ch_layout.nb_channels);
                    else
                        av_channel_layout_copy(&in, &frame->ch_layout);
                    swr_free(&swr);
                    if (swr_alloc_set_opts2(&swr, &stereo, AV_SAMPLE_FMT_S16, RATE, &in, (AVSampleFormat)frame->format,
                                            frame->sample_rate, 0, NULL) < 0 || swr_init(swr) < 0)
                        swr_free(&swr);
                    av_channel_layout_uninit(&in);
                    av_channel_layout_copy(&had, &frame->ch_layout);
                    rate = frame->sample_rate;
                    shape = frame->format;
                }
                double time = frame->best_effort_timestamp == AV_NOPTS_VALUE ? at :
                              frame->best_effort_timestamp * av_q2d(m_AudioCodec->pkt_timebase);
                at = time + frame->nb_samples / (double)max(1, frame->sample_rate);
                if (!swr)
                    continue;
                int room = swr_get_out_samples(swr, frame->nb_samples);
                out = (short *)malloc((size_t)max(room, 1) * 4);
                if (out)
                    count = max(0, swr_convert(swr, (uint8_t **)&out, room, (const uint8_t **)frame->extended_data, frame->nb_samples));

                /* a jump lands a little early: skip up to the asked spot */
                int skip = at <= target ? count : time < target ? min(count, (int)((target - time) * RATE)) : 0;
                if (skip)
                    memmove(out, out + skip * 2, (size_t)(count - skip) * 4);
                count -= skip;
                EnterCriticalSection(&m_Lock);
                if (!m_HasBase && count && serial == m_Serial)
                {
                    m_AudioBase = max(time, skip ? target : time);
                    m_HasBase = TRUE;
                    WakeAllConditionVariable(&m_Changed);
                }
                LeaveCriticalSection(&m_Lock);
            }

            int used = 0;
            do
            {
                WAVEHDR *head = &blocks->Head[blocks->Next];
                while (head->dwFlags & WHDR_INQUEUE)
                {
                    WaitForSingleObject(m_BufferDone, 100);
                    EnterCriticalSection(&m_Lock);
                    quit = m_Quit;
                    stale = m_SeekTo >= 0 || m_Serial != serial;
                    LeaveCriticalSection(&m_Lock);
                    if (quit || stale)
                        break;
                }
                if (quit || stale)
                    break;
                int take = min(count - used, BLOCK - filled);
                short *to = blocks->Data[blocks->Next] + filled * 2;
                LONG volume = m_Volume;
                for (int i = 0; i < take * 2; i++)
                    to[i] = (short)(out[used * 2 + i] * volume / 256);
                used += take;
                filled += take;
                if (filled == BLOCK || (got < 0 && filled))
                {
                    ZeroMemory(blocks->Data[blocks->Next] + filled * 2, (BLOCK - filled) * 4);
                    head->dwBufferLength = BLOCK * 4;
                    if (waveOutWrite(hwo, head, sizeof(WAVEHDR)) != MMSYSERR_NOERROR)
                    {
                        /* the card is gone, a pulled USB headset for example */
                        EnterCriticalSection(&m_Lock);
                        AudioEnds();
                        LeaveCriticalSection(&m_Lock);
                    }
                    blocks->Next = (blocks->Next + 1) % BLOCKS;
                    filled = 0;
                }
            } while (used < count);
            free(out);
            if (quit || got < 0)
                break;
        }

        if (last && !stale && !quit)
        {
            /* let what is left sound out */
            for (INT i = 0; i < BLOCKS && !quit && !stale; i++)
            {
                while ((blocks->Head[i].dwFlags & WHDR_INQUEUE) && !quit && !stale)
                {
                    WaitForSingleObject(m_BufferDone, 50);
                    EnterCriticalSection(&m_Lock);
                    quit = m_Quit;
                    stale = m_SeekTo >= 0 || m_Serial != serial;
                    LeaveCriticalSection(&m_Lock);
                }
            }
            EnterCriticalSection(&m_Lock);
            if (serial == m_Serial && !quit && !stale)
                AudioEnds();
            LeaveCriticalSection(&m_Lock);
        }
    }

    EnterCriticalSection(&m_Lock);
    m_hwo = NULL;
    LeaveCriticalSection(&m_Lock);
    if (hwo)
    {
        waveOutReset(hwo);
        for (INT i = 0; blocks && i < BLOCKS; i++)
            waveOutUnprepareHeader(hwo, &blocks->Head[i], sizeof(WAVEHDR));
        waveOutClose(hwo);
    }
    free(blocks);
    swr_free(&swr);
    av_channel_layout_uninit(&had);
    av_frame_free(&frame);
}

/***** pictures *****/

void CMedia::SetSize(INT cx, INT cy)
{
    EnterCriticalSection(&m_Lock);
    m_cxWanted = cx;
    m_cyWanted = cy;
    LeaveCriticalSection(&m_Lock);
}

static HBITMAP MakeBitmap(INT cx, INT cy, DWORD **bits)
{
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), cx, -cy, 1, 32, BI_RGB } };
    return CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, (void **)bits, NULL, 0);
}

/* Makes the picture as big as it is shown, in the screen's own kind of pixels, the right way up */
void CMedia::Convert(AVFrame *frame, SwsContext *&sws, CPicture &pic)
{
    EnterCriticalSection(&m_Lock);
    INT cx = m_cxWanted, cy = m_cyWanted;
    LeaveCriticalSection(&m_Lock);
    pic.hbm = NULL;
    if (cx <= 0 || cy <= 0)
    {
        cx = cxVideo;
        cy = cyVideo;
    }
    INT w = Turn & 1 ? cy : cx, h = Turn & 1 ? cx : cy;
    sws = sws_getCachedContext(sws, frame->width, frame->height, (AVPixelFormat)frame->format, w, h, AV_PIX_FMT_BGR0,
                               w < frame->width / 2 ? SWS_AREA : SWS_BILINEAR, NULL, NULL, NULL);
    if (!sws)
        return;
    int space = frame->colorspace == AVCOL_SPC_UNSPECIFIED ? (frame->height >= 720 ? SWS_CS_ITU709 : SWS_CS_ITU601)
                                                           : (int)frame->colorspace;
    sws_setColorspaceDetails(sws, sws_getCoefficients(space), frame->color_range == AVCOL_RANGE_JPEG,
                             sws_getCoefficients(SWS_CS_DEFAULT), 1, 0, 1 << 16, 1 << 16);
    pic.hbm = MakeBitmap(cx, cy, &pic.Bits);
    if (!pic.hbm)
        return;
    pic.cx = cx;
    pic.cy = cy;

    /* the converter may write a few pixels past the end of a line, so it gets lines of its own */
    INT stride = ((w + 31) & ~15) * 4;
    uint8_t *temp = (uint8_t *)av_malloc((size_t)stride * h + 64);
    if (!temp)
        return;
    uint8_t *planes[4] = { temp };
    int strides[4] = { stride };
    sws_scale(sws, frame->data, frame->linesize, 0, frame->height, planes, strides);
    for (INT y = 0; y < h; y++)
    {
        const DWORD *from = (const DWORD *)(temp + (size_t)y * stride);
        switch (Turn)
        {
            case 0:
                CopyMemory(pic.Bits + (size_t)y * cx, from, w * 4);
                break;
            case 1:
                for (INT x = 0; x < w; x++)
                    pic.Bits[(size_t)x * cx + cx - 1 - y] = from[x];
                break;
            case 2:
                for (INT x = 0; x < w; x++)
                    pic.Bits[(size_t)(cy - 1 - y) * cx + cx - 1 - x] = from[x];
                break;
            case 3:
                for (INT x = 0; x < w; x++)
                    pic.Bits[(size_t)(cy - 1 - x) * cx + y] = from[x];
                break;
        }
    }
    av_free(temp);
}

void CMedia::Video()
{
    AVStream *stream = m_Format->streams[m_VideoIndex];
    double unit = av_q2d(stream->time_base), step = 0.04, next = 0;
    AVRational fps = av_guess_frame_rate(m_Format, stream, NULL);
    if (fps.num > 0 && fps.den > 0)
        step = 1 / av_q2d(fps);
    AVFrame *frame = av_frame_alloc();
    SwsContext *sws = NULL;
    int serial = 0;
    ULONGLONG made = 0;
    for (;;)
    {
        EnterCriticalSection(&m_Lock);
        while (!m_Quit && m_VideoQueue.empty())
            WaitChanged(100);
        if (m_Quit)
        {
            LeaveCriticalSection(&m_Lock);
            break;
        }
        CPacket item = m_VideoQueue.front();
        m_VideoQueue.pop_front();
        if (item.Pkt)
            m_Bytes -= item.Pkt->size;
        double target = m_Target;
        WakeAllConditionVariable(&m_Changed);
        LeaveCriticalSection(&m_Lock);

        if (item.Serial != serial)
        {
            serial = item.Serial;
            next = target;
            m_Video->Flush();
        }
        BOOL last = !item.Pkt, stop = FALSE, pending = TRUE;
        while (pending && !stop)
        {
            /* a full decoder wants its pictures taken first */
            pending = m_Video->Send(item.Pkt) == AVERROR(EAGAIN);
            BOOL any = FALSE;
            while (!stop && m_Video->Receive(frame) >= 0)
            {
                any = TRUE;
                CPicture pic = { };
                pic.Time = frame->best_effort_timestamp != AV_NOPTS_VALUE ? frame->best_effort_timestamp * unit : next;
                pic.Serial = serial;
                next = pic.Time + step;

                /* too late already: leave some out, but never stand still */
                EnterCriticalSection(&m_Lock);
                BOOL skip = next <= target || (!m_ShowNext && !m_Paused && pic.Time < Clock() - 0.1 && GetTickCount64() - made < 400);
                LeaveCriticalSection(&m_Lock);
                if (!skip)
                {
                    Convert(frame, sws, pic);
                    made = GetTickCount64();
                }
                av_frame_unref(frame);

                EnterCriticalSection(&m_Lock);
                while (!m_Quit && m_SeekTo < 0 && serial == m_Serial && m_Ready.size() >= AHEAD)
                    WaitChanged(100);
                stop = m_Quit || m_SeekTo >= 0 || serial != m_Serial;
                if (pic.hbm && !stop)
                {
                    m_Ready.push_back(pic);
                    WakeAllConditionVariable(&m_Changed);
                }
                else if (pic.hbm)
                {
                    DeleteObject(pic.hbm);
                }
                LeaveCriticalSection(&m_Lock);
            }
            if (!any)
                break;
        }
        av_packet_free(&item.Pkt);
        if (last)
        {
            EnterCriticalSection(&m_Lock);
            if (serial == m_Serial)
            {
                m_VideoDone = TRUE;
                WakeAllConditionVariable(&m_Changed);
            }
            LeaveCriticalSection(&m_Lock);
        }
    }
    sws_freeContext(sws);
    av_frame_free(&frame);
}

/* Puts every picture up when it is due, and says when it's all over */
void CMedia::Present()
{
    EnterCriticalSection(&m_Lock);
    while (!m_Quit)
    {
        DWORD wait = 100;
        if (!m_Ready.empty())
        {
            double left = m_Ready.front().Time - Clock();
            if (m_ShowNext || (!m_Paused && left <= 0.002))
            {
                /* skip those that are over already */
                while (!m_ShowNext && m_Ready.size() > 1 && m_Ready[1].Time <= Clock())
                {
                    DeleteObject(m_Ready.front().hbm);
                    m_Ready.pop_front();
                }
                if (m_Shown.hbm)
                    DeleteObject(m_Shown.hbm);
                m_Shown = m_Ready.front();
                m_Ready.pop_front();
                m_ShowNext = FALSE;
                WakeAllConditionVariable(&m_Changed);
                PostMessageW(m_hwnd, WM_MEDIA_FRAME, Id, 0);
                continue;
            }
            if (!m_Paused)
                wait = (DWORD)max(1.0, min(100.0, left * 1000));
        }
        else if (m_Eof && m_VideoDone && m_AudioDone && !m_Paused && !m_EndSent && m_SeekTo < 0 &&
                 (HasVideo || !m_NoCard || Clock() >= Duration))
        {
            m_EndSent = TRUE;
            PostMessageW(m_hwnd, WM_MEDIA_END, Id, 0);
        }
        WaitChanged(wait);
    }
    LeaveCriticalSection(&m_Lock);
}

void CMedia::Paint(HDC hdc, const RECT &rc)
{
    EnterCriticalSection(&m_Lock);
    if (m_Shown.hbm)
    {
        HDC from = CreateCompatibleDC(hdc);
        HGDIOBJ old = SelectObject(from, m_Shown.hbm);
        INT cx = rc.right - rc.left, cy = rc.bottom - rc.top;
        if (cx == m_Shown.cx && cy == m_Shown.cy)
        {
            BitBlt(hdc, rc.left, rc.top, cx, cy, from, 0, 0, SRCCOPY);
        }
        else
        {
            SetStretchBltMode(hdc, COLORONCOLOR);
            StretchBlt(hdc, rc.left, rc.top, cx, cy, from, 0, 0, m_Shown.cx, m_Shown.cy, SRCCOPY);
        }
        SelectObject(from, old);
        DeleteDC(from);
    }
    else
    {
        FillRect(hdc, &rc, (HBRUSH)GetStockObject(BLACK_BRUSH));
    }
    LeaveCriticalSection(&m_Lock);
}

HBITMAP CoverBitmap(const AVFrame *cover, INT size, INT &cx, INT &cy)
{
    if (!cover || cover->width <= 0 || cover->height <= 0)
        return NULL;
    double f = min((double)size / cover->width, (double)size / cover->height);
    cx = max(1, (INT)(cover->width * f + 0.5));
    cy = max(1, (INT)(cover->height * f + 0.5));
    DWORD *bits;
    HBITMAP hbm = MakeBitmap(cx, cy, &bits);
    SwsContext *sws = sws_getContext(cover->width, cover->height, (AVPixelFormat)cover->format, cx, cy, AV_PIX_FMT_BGR0,
                                     SWS_AREA, NULL, NULL, NULL);
    INT stride = ((cx + 31) & ~15) * 4;
    uint8_t *temp = (uint8_t *)av_malloc((size_t)stride * cy + 64);
    if (hbm && sws && temp)
    {
        uint8_t *planes[4] = { temp };
        int strides[4] = { stride };
        sws_scale(sws, cover->data, cover->linesize, 0, cover->height, planes, strides);
        for (INT y = 0; y < cy; y++)
            CopyMemory(bits + (size_t)y * cx, temp + (size_t)y * stride, cx * 4);
    }
    av_free(temp);
    sws_freeContext(sws);
    return hbm;
}
