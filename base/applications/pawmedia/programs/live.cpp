/*
 * PROJECT:     PawOS live wallpaper
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Shows an animated scene or a silent video behind the desktop icons
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * pawlive.exe                          shows what was picked (Display Properties and the shell start it this way)
 * pawlive.exe /still VIDEO PICTURE     saves one picture of a video as a bitmap; the exit code is a LiveResult
 * pawlive.exe /frames SCENE CX CY SECONDS PICTURE   saves how a scene looks after that time, for testing
 *
 * HKCU\Software\PawOS\LiveWallpaper:
 *   Source     "scene:firstsnow" or the full name of a video. Missing or empty: nothing moves
 *   Still      the bitmap that was made the ordinary wallpaper at the same time. As soon as another one is set, by
 *              whichever program, that one is what the person wants to see: we clear Source and leave
 *   OnBattery  1: keep moving on battery too
 *
 * It rests while nobody can see it (a game, a full-screen or maximized window, the screen saver, the locked screen) and on
 * battery, and draws fewer pictures when the PC is slow. No internet, no sound, nothing is written down about anybody.
 */

#include "precomp.h"
#include "engine.h"
#include "scenes.h"
#include <objidl.h>
#include <gdiplus.h>

HINSTANCE g_hInstance;

#define KEY_LIVE    L"Software\\PawOS\\LiveWallpaper"
#define CLASS_NAME  L"PawLiveWallpaper"
#define BEST_RATE   30.0
#define LEAST_RATE  8.0

enum LiveResult { LIVE_OK, LIVE_BROKEN, LIVE_NEEDS_H264, LIVE_NO_DECODER, LIVE_NOT_SAVED };

/***** pictures in memory *****/

struct CBitmap : CCanvas
{
    HBITMAP hbm;
    HDC hdc;

    CBitmap() : hbm(NULL), hdc(NULL) { Bits = NULL; cx = cy = 0; }
    ~CBitmap() { Free(); }
    CBitmap(const CBitmap &) = delete;
    CBitmap &operator=(const CBitmap &) = delete;

    void Free()
    {
        if (hdc)
            DeleteDC(hdc);
        if (hbm)
            DeleteObject(hbm);
        hdc = NULL;
        hbm = NULL;
        Bits = NULL;
        cx = cy = 0;
    }

    BOOL Make(INT width, INT height)
    {
        BITMAPINFO bmi = {};
        Free();
        if (width <= 0 || height <= 0)
            return FALSE;
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = width;
        bmi.bmiHeader.biHeight = -height;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        hbm = CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, (void **)&Bits, NULL, 0);
        hdc = hbm ? CreateCompatibleDC(NULL) : NULL;
        if (!hdc)
        {
            Free();
            return FALSE;
        }
        SelectObject(hdc, hbm);
        cx = width;
        cy = height;
        return TRUE;
    }

    BOOL Save(LPCWSTR path) const
    {
        BITMAPFILEHEADER bf = {};
        BITMAPINFOHEADER bi = {};
        DWORD done, cb = cx * cy * 4;
        HANDLE hFile = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        if (hFile == INVALID_HANDLE_VALUE)
            return FALSE;
        bf.bfType = 0x4D42;
        bf.bfOffBits = sizeof(bf) + sizeof(bi);
        bf.bfSize = bf.bfOffBits + cb;
        bi.biSize = sizeof(bi);
        bi.biWidth = cx;
        bi.biHeight = cy;
        bi.biPlanes = 1;
        bi.biBitCount = 32;
        BOOL ok = WriteFile(hFile, &bf, sizeof(bf), &done, NULL) && WriteFile(hFile, &bi, sizeof(bi), &done, NULL);
        for (INT y = cy - 1; ok && y >= 0; y--)
            ok = WriteFile(hFile, Bits + (size_t)y * cx, cx * 4, &done, NULL) && done == (DWORD)cx * 4;
        CloseHandle(hFile);
        if (!ok)
            DeleteFileW(path);
        return ok;
    }
};

/* Fills the bitmap with a picture file, cut to the bitmap's shape. Returns the picture's own size too */
static BOOL LoadPicture(LPCWSTR path, CBitmap &to, INT &cxPicture, INT &cyPicture)
{
    Gdiplus::Bitmap picture(path);
    if (picture.GetLastStatus() != Gdiplus::Ok || !picture.GetWidth() || !picture.GetHeight())
        return FALSE;
    cxPicture = picture.GetWidth();
    cyPicture = picture.GetHeight();

    CBitmap whole;
    if (!whole.Make(cxPicture, cyPicture + 1))  /* FFmpeg reads a little past the last row */
        return FALSE;
    Gdiplus::BitmapData data;
    Gdiplus::Rect all(0, 0, cxPicture, cyPicture);
    if (picture.LockBits(&all, Gdiplus::ImageLockModeRead, PixelFormat32bppRGB, &data) != Gdiplus::Ok)
        return FALSE;
    for (INT y = 0; y < cyPicture; y++)
        memcpy(whole.Bits + (size_t)y * cxPicture, (BYTE *)data.Scan0 + (ptrdiff_t)y * data.Stride, cxPicture * 4);
    picture.UnlockBits(&data);

    /* FFmpeg's scaler: quick, and smooth in both directions */
    double zoom = max(to.cx / (double)cxPicture, to.cy / (double)cyPicture);
    INT cx = min(cxPicture, (INT)(to.cx / zoom + 0.5)), cy = min(cyPicture, (INT)(to.cy / zoom + 0.5));
    INT left = (cxPicture - cx) / 2, top = (cyPicture - cy) / 2;
    SwsContext *sws = sws_getContext(cx, cy, AV_PIX_FMT_BGR0, to.cx, to.cy, AV_PIX_FMT_BGR0, SWS_BICUBIC, NULL, NULL, NULL);
    if (!sws)
        return FALSE;
    const uint8_t *from[4] = { (uint8_t *)(whole.Bits + (size_t)top * cxPicture + left) };
    int fromLine[4] = { cxPicture * 4 }, toLine[4] = { to.cx * 4 };
    uint8_t *into[4] = { (uint8_t *)to.Bits };
    sws_scale(sws, from, fromLine, 0, cy, into, toLine);
    sws_freeContext(sws);
    return TRUE;
}

static CScene *MakeScene(LPCWSTR id, const CBitmap &frame, CBitmap &base)
{
    for (INT i = 0; i < g_cScenes; i++)
    {
        if (_wcsicmp(g_Scenes[i].Id, id))
            continue;
        WCHAR path[MAX_PATH];
        INT cx, cy;
        GetWindowsDirectoryW(path, MAX_PATH);
        PathAppendW(path, L"Web\\Wallpaper");
        PathAppendW(path, g_Scenes[i].Picture);
        if (!base.Make(frame.cx, frame.cy) || !LoadPicture(path, base, cx, cy))
            return NULL;
        CScene *scene = g_Scenes[i].Make();
        scene->Attach(base, frame, cx, cy);
        return scene;
    }
    return NULL;
}

/***** videos: one picture after the other, round and round, without sound *****/

struct CPlain : CVideoDecoder
{
    AVCodecContext *Codec;
    ~CPlain() { avcodec_free_context(&Codec); }
    int Send(const AVPacket *pkt) { return avcodec_send_packet(Codec, pkt); }
    int Receive(AVFrame *frame) { return avcodec_receive_frame(Codec, frame); }
    void Flush() { avcodec_flush_buffers(Codec); }
};

class CVideo
{
    AVFormatContext *m_Format = NULL;
    CVideoDecoder *m_Decoder = NULL;
    SwsContext *m_Sws = NULL;
    AVFrame *m_Frame = NULL;
    AVPacket *m_Packet = NULL;
    AVStream *m_Stream = NULL;
    int m_Index = -1;
    BOOL m_Eof = FALSE;
    BOOL m_Any = FALSE;             /* this round had a picture */
    double m_Round = 0;             /* where this round starts on our clock */
    double m_Last = 0, m_Length = 1.0 / 25;
    double m_First = -1;
    INT m_Turn = 0;

public:
    double Due = 0;                 /* when the picture in hand is to be seen */

    ~CVideo()
    {
        sws_freeContext(m_Sws);
        av_frame_free(&m_Frame);
        av_packet_free(&m_Packet);
        delete m_Decoder;
        avformat_close_input(&m_Format);
    }

    LiveResult Open(LPCWSTR path)
    {
        char name[MAX_PATH * 8] = "file:";
        if (!WideCharToMultiByte(CP_UTF8, 0, path, -1, name + 5, sizeof(name) - 5, NULL, NULL) ||
            avformat_open_input(&m_Format, name, NULL, NULL) < 0 || avformat_find_stream_info(m_Format, NULL) < 0)
            return LIVE_BROKEN;
        m_Index = av_find_best_stream(m_Format, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
        if (m_Index < 0)
            return LIVE_BROKEN;
        for (unsigned i = 0; i < m_Format->nb_streams; i++)
            m_Format->streams[i]->discard = (int)i == m_Index ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
        m_Stream = m_Format->streams[m_Index];
        AVCodecParameters *par = m_Stream->codecpar;

        const AVCodec *codec = avcodec_find_decoder(par->codec_id);
        AVCodecContext *context = codec ? avcodec_alloc_context3(codec) : NULL;
        if (context)
        {
            /* a wallpaper leaves most of the processor alone */
            SYSTEM_INFO si;
            GetSystemInfo(&si);
            context->thread_count = max(1, min(4, (INT)si.dwNumberOfProcessors / 2));
            context->pkt_timebase = m_Stream->time_base;
            if (avcodec_parameters_to_context(context, par) < 0 || avcodec_open2(context, codec, NULL) < 0)
                avcodec_free_context(&context);
        }
        if (context)
        {
            CPlain *plain = new CPlain;
            plain->Codec = context;
            m_Decoder = plain;
        }
        else if (par->codec_id == AV_CODEC_ID_H264)
        {
            m_Decoder = MakeH264Decoder(m_Stream);
            if (!m_Decoder)
                return LIVE_NEEDS_H264;
        }
        if (!m_Decoder)
            return LIVE_NO_DECODER;

        const AVPacketSideData *side = av_packet_side_data_get(par->coded_side_data, par->nb_coded_side_data,
                                                               AV_PKT_DATA_DISPLAYMATRIX);
        if (side && side->size >= 9 * sizeof(int32_t))
        {
            double angle = av_display_rotation_get((const int32_t *)side->data);
            if (angle == angle)
                m_Turn = ((INT)floor(-angle / 90 + 0.5) % 4 + 4) % 4;
        }
        AVRational rate = av_guess_frame_rate(m_Format, m_Stream, NULL);
        if (rate.num > 0 && rate.den > 0)
            m_Length = min(1.0, max(1.0 / 240, av_q2d(av_inv_q(rate))));
        m_Frame = av_frame_alloc();
        m_Packet = av_packet_alloc();
        return m_Frame && m_Packet ? LIVE_OK : LIVE_BROKEN;
    }

    /* Decodes the next picture and sets Due. At the end it goes on with the first one */
    BOOL Next()
    {
        for (INT tries = 0; tries < 100000; tries++)
        {
            int error = m_Decoder->Receive(m_Frame);
            if (error >= 0)
            {
                double at = m_Last + m_Length;
                int64_t pts = m_Frame->best_effort_timestamp != AV_NOPTS_VALUE ? m_Frame->best_effort_timestamp : m_Frame->pts;
                if (pts != AV_NOPTS_VALUE)
                {
                    double stamp = pts * av_q2d(m_Stream->time_base);
                    if (m_First < 0 || stamp < m_First)
                        m_First = stamp;
                    at = m_Round + stamp - m_First;
                }
                /* broken times: just keep going */
                if (at < m_Last || at > m_Last + 10)
                    at = m_Last + m_Length;
                m_Last = Due = at;
                m_Any = TRUE;
                return TRUE;
            }
            if (error == AVERROR_EOF || (error == AVERROR(EAGAIN) && m_Eof))
            {
                if (!m_Any)
                    return FALSE;
                m_Any = m_Eof = FALSE;
                m_Round = m_Last + m_Length;
                if (av_seek_frame(m_Format, m_Index, m_Stream->start_time != AV_NOPTS_VALUE ? m_Stream->start_time : 0,
                                  AVSEEK_FLAG_BACKWARD) < 0 &&
                    avformat_seek_file(m_Format, -1, INT64_MIN, 0, INT64_MAX, AVSEEK_FLAG_BYTE) < 0)
                    return FALSE;
                m_Decoder->Flush();
                continue;
            }
            if (error != AVERROR(EAGAIN))
            {
                /* a damaged piece: skip it */
            }
            if (av_read_frame(m_Format, m_Packet) < 0)
            {
                m_Eof = TRUE;
                m_Decoder->Send(NULL);
                continue;
            }
            if (m_Packet->stream_index == m_Index)
                m_Decoder->Send(m_Packet);
            av_packet_unref(m_Packet);
        }
        return FALSE;
    }

    void Skip(double seconds)
    {
        /* after a rest, or when the PC can't keep up: go on from here instead of racing */
        m_Round += seconds;
        m_Last += seconds;
        Due += seconds;
    }

    INT Width() const { return m_Turn & 1 ? m_Frame->height : ShownWidth(); }
    INT Height() const { return m_Turn & 1 ? ShownWidth() : m_Frame->height; }
    INT ShownWidth() const
    {
        AVRational shape = av_guess_sample_aspect_ratio(m_Format, m_Stream, m_Frame);
        double k = shape.num > 0 && shape.den > 0 ? av_q2d(shape) : 1;
        return max(1, (INT)(m_Frame->width * (k < 0.1 || k > 10 ? 1 : k) + 0.5));
    }

    /* The picture in hand, filling the whole canvas; what doesn't fit is cut off evenly */
    BOOL Show(CCanvas &to)
    {
        if (m_Turn)
        {
            CBitmap flat;
            INT cx = m_Turn & 1 ? to.cy : to.cx, cy = m_Turn & 1 ? to.cx : to.cy;
            if (!flat.Make(cx, cy) || !Scale(flat))
                return FALSE;
            for (INT y = 0; y < to.cy; y++)
            {
                DWORD *row = to.Bits + (size_t)y * to.cx;
                for (INT x = 0; x < to.cx; x++)
                {
                    INT sx = m_Turn == 1 ? y : m_Turn == 2 ? cx - 1 - x : cx - 1 - y;
                    INT sy = m_Turn == 1 ? cy - 1 - x : m_Turn == 2 ? cy - 1 - y : x;
                    row[x] = flat.Bits[(size_t)sy * cx + sx];
                }
            }
            return TRUE;
        }
        return Scale(to);
    }

private:
    BOOL Scale(CCanvas &to)
    {
        const AVPixFmtDescriptor *about = av_pix_fmt_desc_get((AVPixelFormat)m_Frame->format);
        if (!about)
            return FALSE;
        double cxShown = ShownWidth(), zoom = max(to.cx / cxShown, to.cy / (double)m_Frame->height);
        INT cx = min(m_Frame->width, (INT)(to.cx / zoom * m_Frame->width / cxShown + 0.5));
        INT cy = min(m_Frame->height, (INT)(to.cy / zoom + 0.5));
        INT stepX = 1 << about->log2_chroma_w, stepY = 1 << about->log2_chroma_h;
        INT left = (m_Frame->width - cx) / 2 / stepX * stepX, top = (m_Frame->height - cy) / 2 / stepY * stepY;

        AVFrame *part = av_frame_clone(m_Frame);
        if (!part)
            return FALSE;
        part->crop_left = left;
        part->crop_top = top;
        part->crop_right = m_Frame->width - cx - left;
        part->crop_bottom = m_Frame->height - cy - top;
        av_frame_apply_cropping(part, AV_FRAME_CROP_UNALIGNED);

        m_Sws = sws_getCachedContext(m_Sws, part->width, part->height, (AVPixelFormat)part->format,
                                     to.cx, to.cy, AV_PIX_FMT_BGR0, SWS_FAST_BILINEAR, NULL, NULL, NULL);
        if (m_Sws)
        {
            const int *matrix = sws_getCoefficients(part->colorspace == AVCOL_SPC_BT709 ||
                (part->colorspace == AVCOL_SPC_UNSPECIFIED && m_Frame->height >= 720) ? SWS_CS_ITU709 : SWS_CS_DEFAULT);
            sws_setColorspaceDetails(m_Sws, matrix, part->color_range == AVCOL_RANGE_JPEG, matrix, 1, 0, 1 << 16, 1 << 16);
            uint8_t *into[4] = { (uint8_t *)to.Bits };
            int line[4] = { to.cx * 4 };
            sws_scale(m_Sws, part->data, part->linesize, 0, part->height, into, line);
        }
        av_frame_free(&part);
        return m_Sws != NULL;
    }
};

/***** the desktop *****/

struct CScreen
{
    HWND hwnd = NULL;
    RECT rc = {};                   /* on the virtual screen */
    CBitmap Base, Frame;
    CScene *Scene = NULL;

    ~CScreen()
    {
        if (hwnd)
            DestroyWindow(hwnd);
        delete Scene;
    }

    /* Only what isn't covered by other windows is ours to draw: nothing left means nobody can see us */
    BOOL IsSeen() const
    {
        RECT box;
        HDC hdc = GetDC(hwnd);
        int kind = GetClipBox(hdc, &box);
        ReleaseDC(hwnd, hdc);
        return kind != NULLREGION && kind != ERROR &&
               (double)(box.right - box.left) * (box.bottom - box.top) > 0.01 * Frame.cx * Frame.cy;
    }

    void Present()
    {
        HDC hdc = GetDC(hwnd);
        GdiFlush();
        if (!Scene)
        {
            BitBlt(hdc, 0, 0, Frame.cx, Frame.cy, Frame.hdc, 0, 0, SRCCOPY);
        }
        else
        {
            for (INT y = 0; y < Scene->cTilesY; y++)
            {
                for (INT x = 0; x < Scene->cTilesX; x++)
                {
                    if (!Scene->IsChanged(x, y))
                        continue;
                    INT first = x;
                    while (x < Scene->cTilesX && Scene->IsChanged(x, y))
                        x++;
                    INT rows = 1;
                    /* whole lines go together */
                    if (first == 0 && x >= Scene->cTilesX)
                    {
                        while (y + rows < Scene->cTilesY && IsWhole(y + rows))
                            rows++;
                    }
                    BitBlt(hdc, first * TILE, y * TILE, (x - first) * TILE, rows * TILE, Frame.hdc, first * TILE, y * TILE, SRCCOPY);
                    y += rows - 1;
                }
            }
        }
        ReleaseDC(hwnd, hdc);
        GdiFlush();
    }

    BOOL IsWhole(INT y) const
    {
        for (INT x = 0; x < Scene->cTilesX; x++)
        {
            if (!Scene->IsChanged(x, y))
                return FALSE;
        }
        return TRUE;
    }
};

static std::vector<CScreen *> g_Screens;
static CVideo *g_Video;
static WCHAR g_szSource[MAX_PATH];
static HWND g_hwndMain, g_hwndBack;
static UINT g_uReload, g_uTaskbar;
static BOOL g_Rebuild = TRUE, g_Quit;

static BOOL ReadText(HKEY root, LPCWSTR key, LPCWSTR name, LPWSTR text, DWORD cch)
{
    DWORD cb = cch * sizeof(WCHAR);
    text[0] = 0;
    return SHGetValueW(root, key, name, NULL, text, &cb) == ERROR_SUCCESS && text[0];
}

/* Is our still picture on the desktop? If not, somebody picked another wallpaper */
static BOOL IsStillOurs()
{
    WCHAR still[MAX_PATH], now[MAX_PATH];
    if (!ReadText(HKEY_CURRENT_USER, KEY_LIVE, L"Still", still, MAX_PATH))
        return TRUE;
    return ReadText(HKEY_CURRENT_USER, L"Control Panel\\Desktop", L"Wallpaper", now, MAX_PATH) && !_wcsicmp(still, now);
}

static BOOL CALLBACK FindIconsProc(HWND hwnd, LPARAM lParam)
{
    if (!FindWindowExW(hwnd, NULL, L"SHELLDLL_DefView", NULL))
        return TRUE;
    *(HWND *)lParam = FindWindowExW(NULL, hwnd, L"WorkerW", NULL);
    return *(HWND *)lParam == NULL;
}

static HWND FindBack()
{
    HWND hwnd = NULL, hwndProgman = FindWindowW(L"Progman", NULL);
    DWORD_PTR result;
    if (!hwndProgman)
        return NULL;
    SendMessageTimeoutW(hwndProgman, 0x052C, 0, 0, SMTO_NORMAL, 5000, &result);
    EnumWindows(FindIconsProc, (LPARAM)&hwnd);
    return hwnd;
}

static LRESULT CALLBACK ScreenProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_ERASEBKGND:
            return TRUE;
        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            for (CScreen *screen : g_Screens)
            {
                if (screen->hwnd == hwnd)
                    BitBlt(hdc, 0, 0, screen->Frame.cx, screen->Frame.cy, screen->Frame.hdc, 0, 0, SRCCOPY);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_NCHITTEST:
            return HTTRANSPARENT;
        case WM_DESTROY:
            /* the shell went away, or the screens changed */
            for (CScreen *screen : g_Screens)
            {
                if (screen->hwnd == hwnd)
                    screen->hwnd = NULL;
            }
            g_Rebuild = TRUE;
            return 0;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static BOOL CALLBACK MonitorProc(HMONITOR hMonitor, HDC, LPRECT prc, LPARAM lParam)
{
    ((std::vector<RECT> *)lParam)->push_back(*prc);
    return TRUE;
}

static void DropAll()
{
    std::vector<CScreen *> screens;
    screens.swap(g_Screens);
    for (CScreen *screen : screens)
        delete screen;
    delete g_Video;
    g_Video = NULL;
}

/* FALSE: there is nothing to show */
static BOOL Build()
{
    DropAll();
    if (!ReadText(HKEY_CURRENT_USER, KEY_LIVE, L"Source", g_szSource, MAX_PATH))
        return FALSE;

    g_hwndBack = FindBack();
    if (!g_hwndBack)
        return TRUE;                /* no desktop yet: try again */

    BOOL scene = !_wcsnicmp(g_szSource, L"scene:", 6);
    if (!scene)
    {
        g_Video = new CVideo;
        if (g_Video->Open(g_szSource) != LIVE_OK || !g_Video->Next())
            return FALSE;           /* gone or unreadable: the still picture stays */
    }

    std::vector<RECT> monitors;
    EnumDisplayMonitors(NULL, NULL, MonitorProc, (LPARAM)&monitors);
    for (const RECT &rc : monitors)
    {
        CScreen *screen = new CScreen;
        screen->rc = rc;
        if (!screen->Frame.Make(rc.right - rc.left, rc.bottom - rc.top))
        {
            delete screen;
            continue;
        }
        if (scene)
        {
            screen->Scene = MakeScene(g_szSource + 6, screen->Frame, screen->Base);
            if (!screen->Scene)
            {
                delete screen;
                return FALSE;
            }
        }
        else
        {
            g_Video->Show(screen->Frame);
        }
        g_Screens.push_back(screen);

        /* the window comes last, so that its first picture is a whole one */
        POINT pt = { rc.left, rc.top };
        ScreenToClient(g_hwndBack, &pt);
        screen->hwnd = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_NOPARENTNOTIFY, CLASS_NAME, L"", WS_POPUP, 0, 0,
                                       screen->Frame.cx, screen->Frame.cy, NULL, NULL, g_hInstance, NULL);
        if (!screen->hwnd)
            continue;
        SetWindowLongPtrW(screen->hwnd, GWL_STYLE, WS_CHILD | WS_CLIPSIBLINGS);
        SetParent(screen->hwnd, g_hwndBack);
        SetWindowPos(screen->hwnd, HWND_TOP, pt.x, pt.y, screen->Frame.cx, screen->Frame.cy, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    g_Rebuild = g_Screens.empty();
    return TRUE;
}

static LRESULT CALLBACK MainProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if ((uMsg == g_uReload && g_uReload) || (uMsg == g_uTaskbar && g_uTaskbar) || uMsg == WM_DISPLAYCHANGE)
    {
        g_Rebuild = TRUE;
        return 0;
    }
    switch (uMsg)
    {
        case WM_SETTINGCHANGE:
            if (wParam == SPI_SETDESKWALLPAPER && !IsStillOurs())
            {
                SHDeleteValueW(HKEY_CURRENT_USER, KEY_LIVE, L"Source");
                g_Quit = TRUE;
            }
            return 0;
        case WM_CLOSE:
        case WM_ENDSESSION:
            if (uMsg == WM_CLOSE || wParam)
                g_Quit = TRUE;
            return 0;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

/* Reasons to rest that have nothing to do with a single screen */
static BOOL IsRestTime()
{
    SYSTEM_POWER_STATUS power;
    BOOL saver = FALSE;
    if (GetSystemPowerStatus(&power) && power.ACLineStatus == 0)
    {
        DWORD on = 0, cb = sizeof(on);
        SHGetValueW(HKEY_CURRENT_USER, KEY_LIVE, L"OnBattery", NULL, &on, &cb);
        if (!on)
            return TRUE;
    }
    if (SystemParametersInfoW(SPI_GETSCREENSAVERRUNNING, 0, &saver, 0) && saver)
        return TRUE;
    /* the locked screen, another person's desktop */
    HDESK hDesk = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!hDesk)
        return TRUE;
    CloseDesktop(hDesk);
    return FALSE;
}

static double Clock()
{
    static LARGE_INTEGER s_Rate;
    LARGE_INTEGER now;
    if (!s_Rate.QuadPart)
        QueryPerformanceFrequency(&s_Rate);
    QueryPerformanceCounter(&now);
    return now.QuadPart / (double)s_Rate.QuadPart;
}

static void Run()
{
    double zero = Clock(), last = 0, next = 0, look = 0, rate = BEST_RATE, cost = 0;
    INT since = 0;
    BOOL resting = FALSE;
    std::vector<BYTE> seen;

    timeBeginPeriod(5);
    while (!g_Quit)
    {
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            if (msg.message == WM_QUIT)
                g_Quit = TRUE;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (g_Quit)
            break;

        double now = Clock() - zero;
        if (g_Rebuild)
        {
            if (!Build())
                break;
            if (g_Rebuild)
            {
                MsgWaitForMultipleObjects(0, NULL, FALSE, 1000, QS_ALLINPUT);
                continue;
            }
            /* a fresh start: the video's own clock begins at zero */
            zero = Clock();
            now = last = next = look = 0;
        }

        if (now >= look)
        {
            if (!IsStillOurs())
            {
                /* not every program tells the others about a new wallpaper */
                SHDeleteValueW(HKEY_CURRENT_USER, KEY_LIVE, L"Source");
                break;
            }
            BOOL rest = IsRestTime(), any = FALSE;
            seen.assign(g_Screens.size(), 0);
            for (size_t i = 0; i < g_Screens.size() && !rest; i++)
            {
                seen[i] = g_Screens[i]->hwnd && g_Screens[i]->IsSeen();
                any = any || seen[i];
            }
            if (!IsWindow(g_hwndBack))
                g_Rebuild = TRUE;
            resting = !any;
            look = now + 0.5;
        }
        if (resting || g_Rebuild)
        {
            MsgWaitForMultipleObjects(0, NULL, FALSE, 500, QS_ALLINPUT);
            /* time stands still meanwhile */
            zero += Clock() - zero - now;
            look = 0;
            next = min(next, now);
            continue;
        }

        double due = g_Video ? g_Video->Due : next;
        if (now < due)
        {
            MsgWaitForMultipleObjects(0, NULL, FALSE, (DWORD)min(500.0, (due - now) * 1000 + 0.5), QS_ALLINPUT);
            continue;
        }

        double begin = Clock();
        if (g_Video)
        {
            BOOL late = now - g_Video->Due > 0.3;
            if (late)
                g_Video->Skip(now - g_Video->Due);
            for (size_t i = 0; i < g_Screens.size(); i++)
            {
                if (seen[i] && g_Video->Show(g_Screens[i]->Frame))
                    g_Screens[i]->Present();
            }
            if (!g_Video->Next())
                break;
            /* other programs come first */
            if (late)
                Sleep(5);
        }
        else
        {
            double step = min(0.2, now - last);
            for (size_t i = 0; i < g_Screens.size(); i++)
            {
                if (!seen[i])
                    continue;
                g_Screens[i]->Scene->Draw(now, step);
                g_Screens[i]->Present();
            }
            last = now;
            /* never more than about a quarter of one processor core */
            cost += Clock() - begin;
            if (++since == 15)
            {
                cost /= since;
                rate = min(BEST_RATE, max(LEAST_RATE, 0.25 / max(cost, 0.0005)));
                cost = 0;
                since = 0;
            }
            next = max(next + 1 / rate, now);
        }
    }
    timeEndPeriod(5);
    DropAll();
}

/***** command line *****/

static LiveResult SaveStill(LPCWSTR video, LPCWSTR picture)
{
    CVideo from;
    CBitmap to;
    LiveResult result = from.Open(video);
    if (result != LIVE_OK)
        return result;
    /* many videos start black: take one from a little later */
    if (!from.Next())
        return LIVE_BROKEN;
    while (from.Due < 1.0)
    {
        double before = from.Due;
        if (!from.Next() || from.Due <= before)
            break;
    }
    double zoom = min(1.0, 1920.0 / max(1, from.Width()));
    if (!to.Make(max(1, (INT)(from.Width() * zoom)), max(1, (INT)(from.Height() * zoom))) || !from.Show(to))
        return LIVE_BROKEN;
    return to.Save(picture) ? LIVE_OK : LIVE_NOT_SAVED;
}

static LiveResult SaveFrames(LPWSTR *argv)
{
    CBitmap frame, base;
    if (!frame.Make(_wtoi(argv[3]), _wtoi(argv[4])))
        return LIVE_BROKEN;
    CScene *scene = MakeScene(argv[2], frame, base);
    if (!scene)
        return LIVE_BROKEN;
    double end = _wtof(argv[5]), begin = Clock();
    INT count = 0;
    for (double t = 0; t < end; t += 1 / BEST_RATE, count++)
        scene->Draw(t, 1 / BEST_RATE);
    WCHAR text[100];
    StringCchPrintfW(text, _countof(text), L"%s: %.2f ms\n", argv[2], (Clock() - begin) * 1000 / max(count, 1));
    char narrow[100];
    DWORD done;
    WideCharToMultiByte(CP_ACP, 0, text, -1, narrow, sizeof(narrow), NULL, NULL);
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), narrow, (DWORD)strlen(narrow), &done, NULL);
    delete scene;
    return frame.Save(argv[6]) ? LIVE_OK : LIVE_BROKEN;
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR, int)
{
    ULONG_PTR token;
    Gdiplus::GdiplusStartupInput input;
    int argc = 0, result = LIVE_OK;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);

    g_hInstance = hInstance;
    av_log_set_level(AV_LOG_QUIET);
    CoInitialize(NULL);
    Gdiplus::GdiplusStartup(&token, &input, NULL);

    if (argc == 4 && !_wcsicmp(argv[1], L"/still"))
        result = SaveStill(argv[2], argv[3]);
    else if (argc == 7 && !_wcsicmp(argv[1], L"/frames"))
        result = SaveFrames(argv);
    else
    {
        g_uReload = RegisterWindowMessageW(L"PawLiveReload");
        g_uTaskbar = RegisterWindowMessageW(L"TaskbarCreated");
        HANDLE hMutex = CreateMutexW(NULL, FALSE, L"Local\\PawLiveWallpaper");
        if (GetLastError() == ERROR_ALREADY_EXISTS)
        {
            /* one is enough: it looks again */
            HWND hwnd = FindWindowW(CLASS_NAME L"Main", NULL);
            if (hwnd)
                PostMessageW(hwnd, g_uReload, 0, 0);
        }
        else if (IsStillOurs())
        {
            WNDCLASSW wc = {};
            wc.hInstance = hInstance;
            wc.lpfnWndProc = MainProc;
            wc.lpszClassName = CLASS_NAME L"Main";
            RegisterClassW(&wc);
            wc.lpfnWndProc = ScreenProc;
            wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
            wc.lpszClassName = CLASS_NAME;
            RegisterClassW(&wc);
            g_hwndMain = CreateWindowExW(WS_EX_TOOLWINDOW, CLASS_NAME L"Main", L"", WS_POPUP, 0, 0, 0, 0, NULL, NULL, hInstance, NULL);
            SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
            Run();
        }
        else
        {
            SHDeleteValueW(HKEY_CURRENT_USER, KEY_LIVE, L"Source");
        }
        if (hMutex)
            CloseHandle(hMutex);
    }

    Gdiplus::GdiplusShutdown(token);
    CoUninitialize();
    ExitProcess(result);
}
