/*
 * PROJECT:     Pawparazzi, PawOS's screenshots and recordings
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Records a part of the screen with sound into a file
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

#include <deque>
#include <string>
#include <vector>

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#define WM_RECORD_ENDED (WM_APP + 20)   /* it stopped by itself. wParam: a RecordResult */

enum RecordResult { RECORD_OK, RECORD_NO_FILE, RECORD_NO_ENCODER, RECORD_FULL, RECORD_LIMIT, RECORD_BROKEN };

/***** encode.cpp: pictures into packets *****/

struct CVideoEncoder
{
    virtual ~CVideoEncoder() {}
    virtual BOOL Open(INT cx, INT cy, INT rate, AVCodecParameters *par) = 0;
    /* time and the packet's times in milliseconds. FALSE: broken. A packet without data: nothing to write */
    virtual BOOL Encode(AVFrame *frame, int64_t time, AVPacket *pkt) = 0;
};

CVideoEncoder *MakeH264Encoder();   /* NULL without Cisco's library */
CVideoEncoder *MakeVp8Encoder();

/***** sound.cpp: what the PC plays and what the microphone hears, mixed *****/

#define SOUND_RATE  48000

class CSound
{
    struct Source;
    Source *m_Sources[2];
    std::vector<float> m_Ring;      /* stereo */
    int64_t m_Done;                 /* frames given away so far */
    float m_Peak;

public:
    CSound();
    ~CSound();
    void Open(BOOL pc, BOOL microphone);    /* on the thread that uses it */
    void Listen(int64_t now, BOOL keep);    /* now: frames since the start; takes what the devices have */
    BOOL Take(int64_t until, float *stereo, INT frames);    /* FALSE: not that far yet */
    float Peak() { float peak = m_Peak; m_Peak = 0; return peak; }
};

/***** record.cpp *****/

struct RecordWish
{
    RECT Area;          /* on the screen */
    HWND Window;        /* or NULL: the area goes along with it */
    BOOL Mp4;
    BOOL Sound, Microphone, Pointer, Smooth;
    std::wstring Path;
};

class CRecorder
{
    RecordWish m_Wish;
    HWND m_hwnd;
    HANDLE m_Threads[3];
    HANDLE m_Stop;
    CRITICAL_SECTION m_Lock, m_Writing;
    CONDITION_VARIABLE m_Changed;
    std::deque<AVFrame *> m_Queue, m_Spare;
    BOOL m_CaptureDone, m_Header;
    volatile LONG m_Result;
    LONGLONG m_Started, m_PausedAt, m_PausedFor, m_Frequency;
    INT m_cx, m_cy;             /* of the video */
    int64_t m_Last;             /* time of the newest picture, in milliseconds */
    AVFormatContext *m_Format;
    AVStream *m_VideoStream, *m_AudioStream;
    AVCodecContext *m_AudioCodec;
    CVideoEncoder *m_Encoder;
    volatile float m_Level;

    HDC m_hdc;
    HBITMAP m_hbm, m_hbmOld;
    DWORD *m_Bits, *m_Before;
    INT m_cxArea, m_cyArea;
    SwsContext *m_Sws;

    static DWORD WINAPI CaptureThread(LPVOID param);
    static DWORD WINAPI EncodeThread(LPVOID param);
    static DWORD WINAPI SoundThread(LPVOID param);
    void Capture();
    void Encode();
    void Listen();
    void Grab();
    BOOL Queue(int64_t time);
    BOOL Write(AVPacket *pkt, AVStream *stream, AVRational base);
    BOOL EncodeSound(AVFrame *frame);
    void Fail(RecordResult result);
    LONGLONG Ticks() const;
    BOOL OpenFile();
    void Free();

public:
    volatile LONG Pictures, Dropped;    /* for the tests */

    CRecorder();
    ~CRecorder();
    RecordResult Start(HWND hwnd, const RecordWish &wish);
    RecordResult Stop();        /* waits until the file is complete */
    void Pause(BOOL pause);
    BOOL IsPaused() const { return m_PausedAt != 0; }
    BOOL IsRunning() const { return m_Threads[0] != NULL; }
    INT Seconds() const;
    ULONGLONG Bytes() const;
    float Level() const { return m_Level; }
    const RecordWish &Wish() const { return m_Wish; }
};
