/*
 * PROJECT:     Pawparazzi, PawOS's screenshots and recordings
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Listens to what the PC plays and to the microphone, and mixes both
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "precomp.h"
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <mmreg.h>
#include <ksmedia.h>
#include "record.h"

#define RING    (SOUND_RATE * 4)            /* frames */
#define AWAY    (SOUND_RATE * 80 / 1000)    /* further off than this: put it where the clock says */

struct CSound::Source
{
    EDataFlow Flow;
    IAudioClient *Client = NULL;
    IAudioCaptureClient *Capture = NULL;
    SwrContext *Swr = NULL;
    INT Channels = 0;
    INT FrameBytes = 0;
    int64_t At = -1;                /* where the next sound goes */
    DWORD Tried = 0;
    std::vector<float> Out;
    std::vector<BYTE> Silence;

    Source(EDataFlow flow) : Flow(flow) {}
    ~Source() { Close(); }

    void Close()
    {
        if (Client)
            Client->Stop();
        if (Capture)
            Capture->Release();
        if (Client)
            Client->Release();
        Capture = NULL;
        Client = NULL;
        swr_free(&Swr);
        At = -1;
    }

    BOOL Open()
    {
        IMMDeviceEnumerator *all = NULL;
        IMMDevice *device = NULL;
        WAVEFORMATEX *format = NULL;
        BOOL done = FALSE;
        Tried = GetTickCount();
        if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), NULL, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void **)&all)) &&
            SUCCEEDED(all->GetDefaultAudioEndpoint(Flow, eConsole, &device)) &&
            SUCCEEDED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, NULL, (void **)&Client)) &&
            SUCCEEDED(Client->GetMixFormat(&format)) &&
            SUCCEEDED(Client->Initialize(AUDCLNT_SHAREMODE_SHARED, Flow == eRender ? AUDCLNT_STREAMFLAGS_LOOPBACK : 0,
                                         10000000, 0, format, NULL)) &&
            SUCCEEDED(Client->GetService(__uuidof(IAudioCaptureClient), (void **)&Capture)))
        {
            static const GUID isFloat = { 3, 0, 0x10, { 0x80, 0, 0, 0xAA, 0, 0x38, 0x9B, 0x71 } };
            BOOL real = format->wFormatTag == WAVE_FORMAT_IEEE_FLOAT ||
                        (format->wFormatTag == WAVE_FORMAT_EXTENSIBLE && ((WAVEFORMATEXTENSIBLE *)format)->SubFormat == isFloat);
            AVSampleFormat kind = real ? AV_SAMPLE_FMT_FLT : format->wBitsPerSample == 16 ? AV_SAMPLE_FMT_S16 :
                                  format->wBitsPerSample == 32 ? AV_SAMPLE_FMT_S32 : AV_SAMPLE_FMT_NONE;
            AVChannelLayout from, to = AV_CHANNEL_LAYOUT_STEREO;
            av_channel_layout_default(&from, format->nChannels);
            FrameBytes = format->nBlockAlign;
            done = kind != AV_SAMPLE_FMT_NONE &&
                   swr_alloc_set_opts2(&Swr, &to, AV_SAMPLE_FMT_FLT, SOUND_RATE, &from, kind, format->nSamplesPerSec, 0, NULL) >= 0 &&
                   swr_init(Swr) >= 0 && SUCCEEDED(Client->Start());
        }
        if (format)
            CoTaskMemFree(format);
        if (device)
            device->Release();
        if (all)
            all->Release();
        if (!done)
            Close();
        return done;
    }
};

CSound::CSound() : m_Ring(RING * 2), m_Done(0), m_Peak(0)
{
    m_Sources[0] = m_Sources[1] = NULL;
}

CSound::~CSound()
{
    delete m_Sources[0];
    delete m_Sources[1];
}

void CSound::Open(BOOL pc, BOOL microphone)
{
    if (pc)
        m_Sources[0] = new Source(eRender);
    if (microphone)
        m_Sources[1] = new Source(eCapture);
    for (INT i = 0; i < 2; i++)
    {
        if (m_Sources[i])
            m_Sources[i]->Open();
    }
}

void CSound::Listen(int64_t now, BOOL keep)
{
    for (INT i = 0; i < 2; i++)
    {
        Source *s = m_Sources[i];
        if (!s)
            continue;
        if (!s->Capture)
        {
            /* not there yet, or the headset was pulled out */
            if (GetTickCount() - s->Tried < 1000 || !s->Open())
                continue;
        }
        UINT32 waiting = 0;
        HRESULT hr;
        s->Out.clear();
        while (SUCCEEDED(hr = s->Capture->GetNextPacketSize(&waiting)) && waiting)
        {
            BYTE *data;
            UINT32 frames;
            DWORD flags;
            hr = s->Capture->GetBuffer(&data, &frames, &flags, NULL, NULL);
            if (hr != S_OK)
                break;
            if (flags & AUDCLNT_BUFFERFLAGS_SILENT)
            {
                s->Silence.assign((size_t)frames * s->FrameBytes, 0);
                data = s->Silence.data();
            }
            size_t old = s->Out.size();
            int room = swr_get_out_samples(s->Swr, frames);
            s->Out.resize(old + (size_t)max(0, room) * 2);
            uint8_t *out = (uint8_t *)(s->Out.data() + old);
            const uint8_t *in = data;
            int got = swr_convert(s->Swr, &out, room, &in, frames);
            s->Out.resize(old + (size_t)max(0, got) * 2);
            s->Capture->ReleaseBuffer(frames);
        }
        if (FAILED(hr))
        {
            s->Close();
            continue;
        }
        int64_t count = (int64_t)s->Out.size() / 2;
        if (!count)
            continue;
        if (!keep)
        {
            s->At = -1;
            continue;
        }
        /* The newest sound happened just now. Two clocks are never the same, so now and then it is put right */
        int64_t at = now - count;
        if (s->At >= 0 && s->At - at < AWAY && at - s->At < AWAY)
            at = s->At;
        s->At = at + count;
        for (int64_t f = 0; f < count; f++)
        {
            int64_t to = at + f;
            if (to < m_Done || to >= m_Done + RING)
                continue;
            for (INT c = 0; c < 2; c++)
            {
                float v = s->Out[(size_t)f * 2 + c];
                m_Ring[(size_t)(to % RING) * 2 + c] += v;
                m_Peak = max(m_Peak, fabsf(v));
            }
        }
    }
}

BOOL CSound::Take(int64_t until, float *stereo, INT frames)
{
    if (m_Done + frames > until)
        return FALSE;
    for (INT f = 0; f < frames; f++, m_Done++)
    {
        float *from = &m_Ring[(size_t)(m_Done % RING) * 2];
        for (INT c = 0; c < 2; c++)
        {
            stereo[f * 2 + c] = max(-1.0f, min(1.0f, from[c]));
            from[c] = 0;
        }
    }
    return TRUE;
}
