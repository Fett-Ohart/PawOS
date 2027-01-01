/*
 * PROJECT:     Pawparazzi, PawOS's screenshots and recordings
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Records a part of the screen with sound into a file
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Three threads: one copies the screen, one turns the pictures into video, one takes care of the sound. Everything runs on
 * the processor, so it works without a graphics driver. A picture that is the same as the one before is left out.
 */

#include "precomp.h"
#include "record.h"

#define QUEUE       4       /* pictures that may wait for the encoder */
#define MAX_CX      3840
#define MAX_CY      2160
#define KEEP_FREE   (200ull * 1024 * 1024)
#define FAT_LIMIT   (4000ull * 1024 * 1024)
#define SOUND_LATE  (SOUND_RATE / 4)        /* the devices get this long to hand over their sound */

CRecorder::CRecorder() : m_hwnd(NULL), m_CaptureDone(FALSE), m_Header(FALSE), m_Result(RECORD_OK), m_Started(0), m_PausedAt(0),
    m_PausedFor(0), m_cx(0), m_cy(0), m_Last(-1), m_Format(NULL), m_VideoStream(NULL), m_AudioStream(NULL), m_AudioCodec(NULL),
    m_Encoder(NULL), m_Level(0), m_hdc(NULL), m_hbm(NULL), m_hbmOld(NULL), m_Bits(NULL), m_Before(NULL), m_cxArea(0), m_cyArea(0),
    m_Sws(NULL), Pictures(0), Dropped(0)
{
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    m_Frequency = f.QuadPart;
    ZeroMemory(m_Threads, sizeof(m_Threads));
    m_Stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    InitializeCriticalSection(&m_Lock);
    InitializeCriticalSection(&m_Writing);
    InitializeConditionVariable(&m_Changed);
}

CRecorder::~CRecorder()
{
    if (IsRunning())
        Stop();
    Free();
    CloseHandle(m_Stop);
    DeleteCriticalSection(&m_Lock);
    DeleteCriticalSection(&m_Writing);
}

static LONGLONG Now()
{
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

/* since the start, without the breaks. Hold m_Lock */
LONGLONG CRecorder::Ticks() const
{
    return (m_PausedAt ? m_PausedAt : Now()) - m_Started - m_PausedFor;
}

INT CRecorder::Seconds() const
{
    return m_Started ? (INT)(Ticks() / m_Frequency) : 0;
}

ULONGLONG CRecorder::Bytes() const
{
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (m_Format && m_Format->pb && IsRunning())
        return (ULONGLONG)max((int64_t)0, avio_tell(m_Format->pb));
    if (!GetFileAttributesExW(m_Wish.Path.c_str(), GetFileExInfoStandard, &data))
        return 0;
    return ((ULONGLONG)data.nFileSizeHigh << 32) | data.nFileSizeLow;
}

void CRecorder::Pause(BOOL pause)
{
    EnterCriticalSection(&m_Lock);
    if (pause && !m_PausedAt)
        m_PausedAt = Now();
    else if (!pause && m_PausedAt)
    {
        m_PausedFor += Now() - m_PausedAt;
        m_PausedAt = 0;
    }
    LeaveCriticalSection(&m_Lock);
}

/* The first trouble ends the recording. What was written so far stays */
void CRecorder::Fail(RecordResult result)
{
    if (InterlockedCompareExchange(&m_Result, result, RECORD_OK) == RECORD_OK)
        PostMessageW(m_hwnd, WM_RECORD_ENDED, result, 0);
}

/***** the file *****/

BOOL CRecorder::OpenFile()
{
    char path[MAX_PATH * 3];
    if (!WideCharToMultiByte(CP_UTF8, 0, m_Wish.Path.c_str(), -1, path, sizeof(path), NULL, NULL) ||
        avformat_alloc_output_context2(&m_Format, NULL, m_Wish.Mp4 ? "mp4" : "webm", path) < 0)
        return FALSE;
    m_VideoStream = avformat_new_stream(m_Format, NULL);
    if (!m_VideoStream)
        return FALSE;
    m_VideoStream->time_base = { 1, 1000 };
    m_VideoStream->avg_frame_rate = { m_Wish.Smooth ? 60 : 30, 1 };
    return avio_open(&m_Format->pb, path, AVIO_FLAG_WRITE) >= 0;
}

BOOL CRecorder::Write(AVPacket *pkt, AVStream *stream, AVRational base)
{
    av_packet_rescale_ts(pkt, base, stream->time_base);
    pkt->stream_index = stream->index;
    EnterCriticalSection(&m_Writing);
    BOOL done = av_interleaved_write_frame(m_Format, pkt) >= 0 && m_Format->pb->error >= 0;
    LeaveCriticalSection(&m_Writing);
    return done;
}

/***** copying the screen *****/

/* The pointer hides while the spot under it is copied. So that nobody sees it blink, that spot is copied on its own: it is
 * small, and done before the screen shows the next picture */
static void CopyScreen(HDC to, INT x, INT y, INT cx, INT cy, const RECT *pointer)
{
    HDC screen = GetDC(NULL);
    RECT area = { x, y, x + cx, y + cy }, spot;
    if (!pointer || !IntersectRect(&spot, &area, pointer))
    {
        BitBlt(to, 0, 0, cx, cy, screen, x, y, SRCCOPY | CAPTUREBLT);
    }
    else
    {
        const RECT parts[] =
        {
            { area.left, area.top, area.right, spot.top }, { area.left, spot.bottom, area.right, area.bottom },
            { area.left, spot.top, spot.left, spot.bottom }, { spot.right, spot.top, area.right, spot.bottom }, spot
        };
        for (const RECT &p : parts)
        {
            if (p.right > p.left && p.bottom > p.top)
                BitBlt(to, p.left - x, p.top - y, p.right - p.left, p.bottom - p.top, screen, p.left, p.top, SRCCOPY | CAPTUREBLT);
        }
    }
    ReleaseDC(NULL, screen);
}

void CRecorder::Grab()
{
    INT x = m_Wish.Area.left, y = m_Wish.Area.top;
    RECT rc, all, spot, part, pointer = { };
    BOOL shown = FALSE;
    if (m_Wish.Window)
    {
        /* it stays in the video when it moves. Minimized or gone: the last picture stays */
        if (!IsWindow(m_Wish.Window) || IsIconic(m_Wish.Window) || !GetWindowRect(m_Wish.Window, &rc))
            return;
        x = rc.left;
        y = rc.top;
    }
    all.left = GetSystemMetrics(SM_XVIRTUALSCREEN);
    all.top = GetSystemMetrics(SM_YVIRTUALSCREEN);
    all.right = all.left + GetSystemMetrics(SM_CXVIRTUALSCREEN);
    all.bottom = all.top + GetSystemMetrics(SM_CYVIRTUALSCREEN);
    SetRect(&spot, x, y, x + m_cxArea, y + m_cyArea);
    if (!IntersectRect(&part, &spot, &all) || !EqualRect(&part, &spot))
        PatBlt(m_hdc, 0, 0, m_cxArea, m_cyArea, BLACKNESS);

    CURSORINFO ci = { sizeof(ci) };
    ICONINFO ii = { };
    if (GetCursorInfo(&ci) && (ci.flags & CURSOR_SHOWING) && ci.hCursor && GetIconInfo(ci.hCursor, &ii))
    {
        BITMAP bm = { };
        GetObjectW(ii.hbmColor ? ii.hbmColor : ii.hbmMask, sizeof(bm), &bm);
        INT cy = ii.hbmColor ? bm.bmHeight : bm.bmHeight / 2;
        SetRect(&pointer, ci.ptScreenPos.x - ii.xHotspot, ci.ptScreenPos.y - ii.yHotspot, 0, 0);
        pointer.right = pointer.left + bm.bmWidth;
        pointer.bottom = pointer.top + cy;
        if (ii.hbmColor)
            DeleteObject(ii.hbmColor);
        DeleteObject(ii.hbmMask);
        shown = TRUE;
    }
    RECT around = pointer;
    InflateRect(&around, 4, 4);
    CopyScreen(m_hdc, x, y, m_cxArea, m_cyArea, shown ? &around : NULL);
    if (shown && m_Wish.Pointer)
        DrawIconEx(m_hdc, pointer.left - x, pointer.top - y, ci.hCursor, 0, 0, 0, NULL, DI_NORMAL);
    GdiFlush();
}

/* FALSE: the encoder is too slow, this picture is left out */
BOOL CRecorder::Queue(int64_t time)
{
    AVFrame *frame = NULL;
    EnterCriticalSection(&m_Lock);
    if (!m_Spare.empty())
    {
        frame = m_Spare.front();
        m_Spare.pop_front();
    }
    LeaveCriticalSection(&m_Lock);
    if (!frame)
        return FALSE;
    const uint8_t *from[4] = { (const uint8_t *)m_Bits };
    int stride[4] = { m_cxArea * 4 };
    sws_scale(m_Sws, from, stride, 0, m_cyArea, frame->data, frame->linesize);
    frame->pts = time;
    EnterCriticalSection(&m_Lock);
    m_Queue.push_back(frame);
    WakeAllConditionVariable(&m_Changed);
    LeaveCriticalSection(&m_Lock);
    return TRUE;
}

void CRecorder::Capture()
{
    SIZE_T size = (SIZE_T)m_cxArea * m_cyArea * 4;
    int64_t step = m_Wish.Smooth ? 16 : 33, next = 0, sent = -1000, looked = 0;
    BOOL again = TRUE;
    for (;;)
    {
        EnterCriticalSection(&m_Lock);
        int64_t time = Ticks() * 1000 / m_Frequency;
        BOOL paused = m_PausedAt != 0;
        LeaveCriticalSection(&m_Lock);
        DWORD wait = paused ? 50 : (DWORD)max((int64_t)0, next - time);
        if (WaitForSingleObject(m_Stop, wait) == WAIT_OBJECT_0 || m_Result != RECORD_OK)
            break;
        if (paused)
            continue;
        if (wait)
        {
            EnterCriticalSection(&m_Lock);
            time = Ticks() * 1000 / m_Frequency;
            LeaveCriticalSection(&m_Lock);
        }
        next = max(next + step, time - step);       /* catches up a little, never a lot */

        Grab();
        if (again || memcmp(m_Bits, m_Before, size) || time - sent >= 1000)
        {
            time = max(time, m_Last + 1);
            again = !Queue(time);
            if (again)
                InterlockedIncrement(&Dropped);
            else
            {
                m_Last = sent = time;
                CopyMemory(m_Before, m_Bits, size);
            }
        }
        if (time - looked >= 3000)
        {
            ULARGE_INTEGER room;
            WCHAR folder[MAX_PATH], root[MAX_PATH], system[32];
            looked = time;
            lstrcpynW(folder, m_Wish.Path.c_str(), _countof(folder));
            PathRemoveFileSpecW(folder);
            if (GetDiskFreeSpaceExW(folder, &room, NULL, NULL) && room.QuadPart < KEEP_FREE)
                Fail(RECORD_FULL);
            if (Bytes() > FAT_LIMIT && GetVolumePathNameW(folder, root, _countof(root)) &&
                GetVolumeInformationW(root, NULL, 0, NULL, NULL, NULL, system, _countof(system)) && !StrCmpNIW(system, L"FAT", 3))
                Fail(RECORD_LIMIT);
        }
    }

    /* the last picture stays until the end */
    EnterCriticalSection(&m_Lock);
    int64_t end = Ticks() * 1000 / m_Frequency;
    LeaveCriticalSection(&m_Lock);
    for (INT i = 0; end > m_Last && !Queue(end) && i < 100; i++)
        Sleep(20);
    m_Last = max(m_Last, end);
    EnterCriticalSection(&m_Lock);
    m_CaptureDone = TRUE;
    WakeAllConditionVariable(&m_Changed);
    LeaveCriticalSection(&m_Lock);
}

/***** pictures into video *****/

void CRecorder::Encode()
{
    AVPacket *pkt = av_packet_alloc();
    for (;;)
    {
        EnterCriticalSection(&m_Lock);
        while (m_Queue.empty() && !m_CaptureDone)
            SleepConditionVariableCS(&m_Changed, &m_Lock, INFINITE);
        AVFrame *frame = m_Queue.empty() ? NULL : m_Queue.front();
        if (frame)
            m_Queue.pop_front();
        LeaveCriticalSection(&m_Lock);
        if (!frame)
            break;
        if (m_Result == RECORD_OK || m_Result == RECORD_FULL || m_Result == RECORD_LIMIT)
        {
            if (!pkt || !m_Encoder->Encode(frame, frame->pts, pkt))
                Fail(RECORD_BROKEN);
            else if (pkt->data)
            {
                InterlockedIncrement(&Pictures);
                if (!Write(pkt, m_VideoStream, { 1, 1000 }))
                    Fail(RECORD_FULL);
            }
            av_packet_unref(pkt);
        }
        EnterCriticalSection(&m_Lock);
        m_Spare.push_back(frame);
        LeaveCriticalSection(&m_Lock);
    }
    av_packet_free(&pkt);
}

/***** sound *****/

/* NULL: nothing more will come */
BOOL CRecorder::EncodeSound(AVFrame *frame)
{
    AVPacket *pkt = av_packet_alloc();
    BOOL done = pkt && avcodec_send_frame(m_AudioCodec, frame) >= 0;
    while (done && avcodec_receive_packet(m_AudioCodec, pkt) >= 0)
    {
        done = Write(pkt, m_AudioStream, m_AudioCodec->time_base);
        av_packet_unref(pkt);
    }
    av_packet_free(&pkt);
    return done;
}

void CRecorder::Listen()
{
    INT count = m_AudioCodec->frame_size;
    std::vector<float> mixed(count * 2);
    AVFrame *frame = av_frame_alloc();
    int64_t done = 0;
    BOOL end = FALSE, good = frame != NULL;
    if (frame)
    {
        frame->format = AV_SAMPLE_FMT_FLTP;
        frame->nb_samples = count;
        frame->sample_rate = SOUND_RATE;
        av_channel_layout_copy(&frame->ch_layout, &m_AudioCodec->ch_layout);
        good = av_frame_get_buffer(frame, 0) >= 0;
    }
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    {
        CSound sound;
        sound.Open(m_Wish.Sound, m_Wish.Microphone);
        while (!end && good)
        {
            end = WaitForSingleObject(m_Stop, 20) == WAIT_OBJECT_0;
            EnterCriticalSection(&m_Lock);
            int64_t now = av_rescale(Ticks(), SOUND_RATE, m_Frequency);
            BOOL paused = m_PausedAt != 0;
            LeaveCriticalSection(&m_Lock);
            sound.Listen(now, !paused);
            m_Level = sound.Peak();
            /* at the end everything, also what would not fill a whole frame */
            int64_t until = end ? now + count - 1 : now - SOUND_LATE;
            while (good && sound.Take(until, mixed.data(), count))
            {
                good = av_frame_make_writable(frame) >= 0;
                for (INT i = 0; good && i < count; i++)
                {
                    ((float *)frame->data[0])[i] = mixed[i * 2];
                    ((float *)frame->data[1])[i] = mixed[i * 2 + 1];
                }
                frame->pts = done;
                done += count;
                good = good && EncodeSound(frame);
            }
            if (m_Result != RECORD_OK)
                end = TRUE;
        }
    }
    CoUninitialize();
    if (good)
        EncodeSound(NULL);
    else
        Fail(RECORD_FULL);
    av_frame_free(&frame);
}

/***** start and stop *****/

DWORD WINAPI CRecorder::CaptureThread(LPVOID param)
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    ((CRecorder *)param)->Capture();
    return 0;
}

DWORD WINAPI CRecorder::EncodeThread(LPVOID param)
{
    ((CRecorder *)param)->Encode();
    return 0;
}

DWORD WINAPI CRecorder::SoundThread(LPVOID param)
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    ((CRecorder *)param)->Listen();
    return 0;
}

RecordResult CRecorder::Start(HWND hwnd, const RecordWish &wish)
{
    Free();
    m_hwnd = hwnd;
    m_Wish = wish;
    m_Result = RECORD_OK;
    m_cxArea = max(16, (INT)(wish.Area.right - wish.Area.left));
    m_cyArea = max(16, (INT)(wish.Area.bottom - wish.Area.top));

    /* as big as it is, but the makers of video want even numbers, and no more than 4K */
    double shrink = min(1.0, min((double)MAX_CX / m_cxArea, (double)MAX_CY / m_cyArea));
    if (shrink == 1.0)
    {
        m_cxArea &= ~1;
        m_cyArea &= ~1;
    }
    m_cx = (INT)(m_cxArea * shrink) & ~1;
    m_cy = (INT)(m_cyArea * shrink) & ~1;

    /* one row more than needed: FFmpeg's fast color code reads a little past the last row */
    BITMAPINFO bmi = { { sizeof(BITMAPINFOHEADER), m_cxArea, -(m_cyArea + 1), 1, 32, BI_RGB } };
    HDC screen = GetDC(NULL);
    m_hdc = CreateCompatibleDC(screen);
    m_hbm = CreateDIBSection(screen, &bmi, DIB_RGB_COLORS, (void **)&m_Bits, NULL, 0);
    ReleaseDC(NULL, screen);
    m_Before = (DWORD *)malloc((SIZE_T)m_cxArea * m_cyArea * 4);
    m_Sws = sws_getContext(m_cxArea, m_cyArea, AV_PIX_FMT_BGR0, m_cx, m_cy, AV_PIX_FMT_YUV420P, SWS_BILINEAR, NULL, NULL, NULL);
    if (!m_hdc || !m_hbm || !m_Before || !m_Sws)
        return Free(), RECORD_BROKEN;
    m_hbmOld = (HBITMAP)SelectObject(m_hdc, m_hbm);
    const int *matrix = sws_getCoefficients(wish.Mp4 ? SWS_CS_ITU709 : SWS_CS_ITU601);
    sws_setColorspaceDetails(m_Sws, matrix, 1, matrix, 0, 0, 1 << 16, 1 << 16);
    for (INT i = 0; i < QUEUE; i++)
    {
        AVFrame *frame = av_frame_alloc();
        if (!frame)
            return Free(), RECORD_BROKEN;
        m_Spare.push_back(frame);
        frame->format = AV_PIX_FMT_YUV420P;
        frame->width = m_cx;
        frame->height = m_cy;
        if (av_frame_get_buffer(frame, 0) < 0)
            return Free(), RECORD_BROKEN;
    }

    if (!OpenFile())
        return Free(), RECORD_NO_FILE;
    RecordResult result = RECORD_OK;
    m_Encoder = wish.Mp4 ? MakeH264Encoder() : MakeVp8Encoder();
    if (!m_Encoder || !m_Encoder->Open(m_cx, m_cy, wish.Smooth ? 60 : 30, m_VideoStream->codecpar))
        result = RECORD_NO_ENCODER;
    if (result == RECORD_OK && (wish.Sound || wish.Microphone))
    {
        const AVCodec *codec = avcodec_find_encoder(wish.Mp4 ? AV_CODEC_ID_AAC : AV_CODEC_ID_OPUS);
        m_AudioStream = avformat_new_stream(m_Format, NULL);
        m_AudioCodec = codec ? avcodec_alloc_context3(codec) : NULL;
        if (m_AudioCodec && m_AudioStream)
        {
            av_channel_layout_default(&m_AudioCodec->ch_layout, 2);
            m_AudioCodec->sample_rate = SOUND_RATE;
            m_AudioCodec->sample_fmt = AV_SAMPLE_FMT_FLTP;
            m_AudioCodec->bit_rate = 192000;
            m_AudioCodec->time_base = { 1, SOUND_RATE };
            m_AudioCodec->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL;   /* FFmpeg's own Opus is marked so */
            if (m_Format->oformat->flags & AVFMT_GLOBALHEADER)
                m_AudioCodec->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
            m_AudioStream->time_base = m_AudioCodec->time_base;
        }
        if (!m_AudioCodec || !m_AudioStream || avcodec_open2(m_AudioCodec, codec, NULL) < 0 ||
            avcodec_parameters_from_context(m_AudioStream->codecpar, m_AudioCodec) < 0)
            result = RECORD_NO_ENCODER;
    }
    if (result == RECORD_OK)
    {
        /* in pieces while it grows, so that a power cut only costs the last seconds. Made whole at the end */
        AVDictionary *options = NULL;
        if (wish.Mp4)
        {
            av_dict_set(&options, "movflags", "+hybrid_fragmented", 0);
            av_dict_set(&options, "frag_duration", "4000000", 0);
        }
        else
            av_dict_set(&options, "cluster_time_limit", "2000", 0);
        m_Header = avformat_write_header(m_Format, &options) >= 0;
        av_dict_free(&options);
        if (!m_Header)
            result = RECORD_NO_FILE;
    }
    if (result != RECORD_OK)
    {
        Free();
        DeleteFileW(m_Wish.Path.c_str());
        return result;
    }

    ResetEvent(m_Stop);
    m_CaptureDone = FALSE;
    m_Last = -1;
    m_Level = 0;
    Pictures = Dropped = 0;
    m_PausedAt = m_PausedFor = 0;
    m_Started = Now();
    timeBeginPeriod(1);
    m_Threads[0] = CreateThread(NULL, 0, CaptureThread, this, 0, NULL);
    m_Threads[1] = CreateThread(NULL, 0, EncodeThread, this, 0, NULL);
    if (m_AudioCodec)
        m_Threads[2] = CreateThread(NULL, 0, SoundThread, this, 0, NULL);
    return RECORD_OK;
}

RecordResult CRecorder::Stop()
{
    if (!IsRunning())
        return RECORD_BROKEN;
    EnterCriticalSection(&m_Lock);
    if (!m_PausedAt)
        m_PausedAt = Now();     /* the sound thread and the picture thread agree on where the end is */
    LeaveCriticalSection(&m_Lock);
    SetEvent(m_Stop);
    for (INT i = 0; i < 3; i++)
    {
        if (!m_Threads[i])
            continue;
        WaitForSingleObject(m_Threads[i], INFINITE);
        CloseHandle(m_Threads[i]);
        m_Threads[i] = NULL;
    }
    timeEndPeriod(1);
    if (av_write_trailer(m_Format) < 0)
        InterlockedCompareExchange(&m_Result, RECORD_FULL, RECORD_OK);
    INT seconds = Seconds();
    Free();
    m_PausedAt = m_Started + seconds * m_Frequency;     /* Seconds() still answers */
    m_PausedFor = 0;
    return (RecordResult)m_Result;
}

void CRecorder::Free()
{
    for (AVFrame *frame : m_Queue)
        av_frame_free(&frame);
    for (AVFrame *frame : m_Spare)
        av_frame_free(&frame);
    m_Queue.clear();
    m_Spare.clear();
    delete m_Encoder;
    m_Encoder = NULL;
    avcodec_free_context(&m_AudioCodec);
    if (m_Format)
    {
        avio_closep(&m_Format->pb);
        avformat_free_context(m_Format);
        m_Format = NULL;
    }
    m_VideoStream = m_AudioStream = NULL;
    m_Header = FALSE;
    sws_freeContext(m_Sws);
    m_Sws = NULL;
    if (m_hdc)
    {
        if (m_hbmOld)
            SelectObject(m_hdc, m_hbmOld);
        DeleteDC(m_hdc);
    }
    if (m_hbm)
        DeleteObject(m_hbm);
    m_hdc = NULL;
    m_hbm = m_hbmOld = NULL;
    m_Bits = NULL;
    free(m_Before);
    m_Before = NULL;
}
