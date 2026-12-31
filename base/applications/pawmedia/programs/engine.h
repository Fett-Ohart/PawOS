/*
 * PROJECT:     PawOS Player
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Plays one file: reads it, decodes it, keeps sound and picture together
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

#include <deque>
#include <string>

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavcodec/bsf.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#define WM_MEDIA_FRAME  (WM_APP + 1)    /* a new picture is due */
#define WM_MEDIA_END    (WM_APP + 2)    /* wParam: which file it was */

enum MediaResult { MEDIA_OK, MEDIA_BROKEN, MEDIA_NOTHING, MEDIA_NO_DECODER, MEDIA_NEEDS_H264 };

/* Turns packets into pictures */
struct CVideoDecoder
{
    virtual ~CVideoDecoder() {}
    virtual int Send(const AVPacket *pkt) = 0;      /* NULL: nothing more will come */
    virtual int Receive(AVFrame *frame) = 0;        /* 0, AVERROR(EAGAIN) or AVERROR_EOF */
    virtual void Flush() = 0;
};

CVideoDecoder *MakeH264Decoder(AVStream *stream);   /* h264.cpp: NULL without Cisco's library */

struct CPicture
{
    HBITMAP hbm;
    DWORD *Bits;
    INT cx, cy;
    double Time;
    int Serial;
};

struct CPacket
{
    AVPacket *Pkt;      /* NULL: the end */
    int Serial;
};

class CMedia
{
    HWND m_hwnd;
    CRITICAL_SECTION m_Lock;
    CONDITION_VARIABLE m_Changed;
    HANDLE m_Threads[4];
    INT m_cThreads;
    BOOL m_Quit;

    AVFormatContext *m_Format;
    AVCodecContext *m_AudioCodec;
    CVideoDecoder *m_Video;
    int m_AudioIndex, m_VideoIndex;
    std::deque<CPacket> m_AudioQueue, m_VideoQueue;
    size_t m_Bytes;
    int m_Serial;               /* goes up with every jump, older packets and pictures are thrown away */
    double m_SeekTo, m_Target;  /* m_SeekTo < 0: no jump asked for */
    BOOL m_Eof;

    std::deque<CPicture> m_Ready;
    CPicture m_Shown;
    BOOL m_VideoDone, m_ShowNext, m_EndSent;
    BOOL m_NoCard = FALSE;
    INT m_cxWanted, m_cyWanted;

    HWAVEOUT m_hwo;
    HANDLE m_BufferDone;
    BOOL m_AudioDone, m_HasBase;
    double m_AudioBase;
    DWORD m_AudioSerial;
    BOOL m_Paused;
    LONG m_Volume;              /* 0 to 256 */
    double m_WallBase;
    ULONGLONG m_WallTick;

    static DWORD WINAPI ReadEntry(LPVOID p) { ((CMedia *)p)->Read(); return 0; }
    static DWORD WINAPI AudioEntry(LPVOID p) { ((CMedia *)p)->Audio(); return 0; }
    static DWORD WINAPI VideoEntry(LPVOID p) { ((CMedia *)p)->Video(); return 0; }
    static DWORD WINAPI PresentEntry(LPVOID p) { ((CMedia *)p)->Present(); return 0; }
    void Start(LPTHREAD_START_ROUTINE entry);
    void Read();
    void Audio();
    void Video();
    void Present();
    double Clock();             /* with the lock held */
    void AudioEnds();
    void DropQueue(std::deque<CPacket> &queue);
    void DropPictures();
    BOOL WaitChanged(DWORD ms) { return SleepConditionVariableCS(&m_Changed, &m_Lock, ms); }
    BOOL PlayBlock(const short *samples, INT count, int serial);
    void Convert(AVFrame *frame, SwsContext *&sws, CPicture &pic);

public:
    INT Id;
    BOOL HasVideo, HasAudio;
    double Duration;            /* seconds, 0 when unknown */
    INT cxVideo, cyVideo;       /* as it should be seen: turned, with square pixels */
    INT Turn;                   /* quarter turns to the right */
    double PixelShape;
    std::wstring Title, Artist, Album, Missing;     /* Missing: the format there is no decoder for */
    AVFrame *Cover;
    BOOL NeedsExtras;                               /* Missing is AV1, which can be added */

    CMedia(HWND hwnd, INT id);
    ~CMedia();
    MediaResult Open(LPCWSTR path);
    void SetPaused(BOOL paused);
    BOOL IsPaused() const { return m_Paused; }
    void Seek(double seconds);
    double Position();
    void SetVolume(INT volume) { InterlockedExchange(&m_Volume, volume); }
    void SetSize(INT cx, INT cy);
    void Paint(HDC hdc, const RECT &rc);
};

HBITMAP CoverBitmap(const AVFrame *cover, INT size, INT &cx, INT &cy);
