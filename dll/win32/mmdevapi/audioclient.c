/*
 * Audio streams and sessions on the PawOS audio engine (audiosrv)
 *
 * Copyright 2010 Maarten Lankhorst for CodeWeavers
 * Copyright 2010-2011 Andrew Eikum for CodeWeavers
 * Copyright 2026 PawOS contributors
 *
 * The shape of the objects follows wineoss.drv of Wine 4.18.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include "precomp.h"

#include <math.h>
#include <winsvc.h>
#include <audioclient.h>
#include <endpointvolume.h>
#include <audiosrv/audioengine.h>

WINE_DEFAULT_DEBUG_CHANNEL(mmdevapi);

#ifndef AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY
#define AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY 0x08000000
#define AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM      0x80000000
#endif

#define NULL_PTR_ERR MAKE_HRESULT(SEVERITY_ERROR, FACILITY_WIN32, RPC_X_NULL_REF_POINTER)

#define PERIOD_TIME     100000          /* 10 ms */
#define MINIMUM_PERIOD  30000
#define MAXIMUM_TIME    (8 * 10000000)
#define MAX_CHANNELS    8

#define MAX_ENDPOINTS   80

/* The real device for each direction is whatever the engine uses. The others are made up. */
static const GUID render_guid  = AE_SPEAKERS_ID;
static const GUID capture_guid = AE_MICROPHONE_ID;

enum sample_type { SAMPLE_U8, SAMPLE_S16, SAMPLE_S24, SAMPLE_S32, SAMPLE_F32, SAMPLE_F64 };

/* RATE CONVERSION ************************************************************/

/* Windowed sinc, computed once per stream for a table of positions between two samples */
#define TAPS    32
#define PHASES  128

struct resampler
{
    double step;                        /* Input frames per output frame */
    double pos;                         /* Of the next output frame, in the input buffer */
    UINT32 held;                        /* Input frames in the buffer */
    UINT32 size;
    UINT32 channels;
    float *input;
    float table[PHASES + 1][TAPS];
};

static void resampler_reset(struct resampler *rs)
{
    memset(rs->input, 0, TAPS / 2 * rs->channels * sizeof(float));
    rs->held = TAPS / 2;
    rs->pos = TAPS / 2;
}

static void resampler_destroy(struct resampler *rs)
{
    if (!rs) return;
    HeapFree(GetProcessHeap(), 0, rs->input);
    HeapFree(GetProcessHeap(), 0, rs);
}

static struct resampler *resampler_create(UINT32 from, UINT32 to, UINT32 max_input, UINT32 channels)
{
    static const double pi = 3.14159265358979323846;
    struct resampler *rs;
    double cutoff, x, sum, value;
    int phase, tap;

    rs = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*rs));
    if (!rs) return NULL;

    rs->channels = channels;
    rs->size = max_input + 2 * TAPS + (UINT32)(from / to) + 2;
    rs->input = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, rs->size * channels * sizeof(float));
    if (!rs->input)
    {
        HeapFree(GetProcessHeap(), 0, rs);
        return NULL;
    }

    rs->step = (double)from / to;
    cutoff = (to < from ? (double)to / from : 1.0) * 0.94;

    for (phase = 0; phase <= PHASES; ++phase)
    {
        sum = 0;
        for (tap = 0; tap < TAPS; ++tap)
        {
            x = tap - (TAPS / 2 - 1) - (double)phase / PHASES;
            value = fabs(x) < 1e-9 ? cutoff : sin(pi * x * cutoff) / (pi * x);
            /* Blackman window */
            value *= 0.42 + 0.5 * cos(2 * pi * x / TAPS) + 0.08 * cos(4 * pi * x / TAPS);
            rs->table[phase][tap] = value;
            sum += value;
        }
        for (tap = 0; tap < TAPS; ++tap)
            rs->table[phase][tap] /= sum;
    }

    resampler_reset(rs);
    return rs;
}

/* Where the next input goes. The caller adds what it wrote to held. */
static float *resampler_input(struct resampler *rs)
{
    return rs->input + rs->held * rs->channels;
}

static UINT32 resampler_process(struct resampler *rs, float *output, UINT32 max_output)
{
    UINT32 done = 0, base, phase, drop;
    const float *in, *a, *b;
    float sum[AE_SURROUND], mix, weight;
    double place;
    UINT32 c;
    int tap;

    while (done < max_output)
    {
        base = (UINT32)rs->pos;
        if (base + TAPS / 2 >= rs->held)
            break;

        place = (rs->pos - base) * PHASES;
        phase = (UINT32)place;
        mix = (float)(place - phase);
        a = rs->table[phase];
        b = rs->table[phase + 1];
        in = rs->input + (base - (TAPS / 2 - 1)) * rs->channels;

        memset(sum, 0, sizeof(sum));
        for (tap = 0; tap < TAPS; ++tap)
        {
            weight = a[tap] + (b[tap] - a[tap]) * mix;
            for (c = 0; c < rs->channels; ++c)
                sum[c] += *in++ * weight;
        }
        for (c = 0; c < rs->channels; ++c)
            *output++ = sum[c];
        ++done;
        rs->pos += rs->step;
    }

    /* Keep only what the next frames still need */
    base = min((UINT32)rs->pos, rs->held);
    if (base > TAPS / 2)
    {
        drop = base - TAPS / 2;
        memmove(rs->input, rs->input + drop * rs->channels,
                (rs->held - drop) * rs->channels * sizeof(float));
        rs->held -= drop;
        rs->pos -= drop;
    }
    return done;
}

/* THE ENGINE *****************************************************************/

static CRITICAL_SECTION control_lock;
static CRITICAL_SECTION_DEBUG control_lock_debug =
{
    0, 0, &control_lock,
    { &control_lock_debug.ProcessLocksList, &control_lock_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": control_lock") }
};
static CRITICAL_SECTION control_lock = { &control_lock_debug, -1, 0, 0, 0, 0 };
static HANDLE control_pipe = INVALID_HANDLE_VALUE;

static BOOL transfer(HANDLE pipe, void *buffer, DWORD size, BOOL write)
{
    DWORD total = 0, done;

    while (total < size)
    {
        if (write ? !WriteFile(pipe, (char *)buffer + total, size - total, &done, NULL)
                  : !ReadFile(pipe, (char *)buffer + total, size - total, &done, NULL))
            return FALSE;
        if (!done)
            return FALSE;
        total += done;
    }
    return TRUE;
}

static HRESULT engine_request(HANDLE pipe, AE_REQUEST *request, AE_REPLY *reply)
{
    request->Version = AE_VERSION;
    if (!transfer(pipe, request, sizeof(*request), TRUE) ||
        !transfer(pipe, reply, sizeof(*reply), FALSE))
    {
        WARN("The audio engine is gone (%u)\n", GetLastError());
        return AUDCLNT_E_SERVICE_NOT_RUNNING;
    }
    return reply->Status;
}

static void start_service(void)
{
    SC_HANDLE manager, service;

    manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!manager) return;
    service = OpenServiceW(manager, L"AudioSrv", SERVICE_START);
    if (service)
    {
        StartServiceW(service, 0, NULL);
        CloseServiceHandle(service);
    }
    CloseServiceHandle(manager);
}

/* Another program could offer a pipe with the same name before the service starts,
 * and get to hear what this one plays. The owner of the real one is the system. */
static BOOL is_engine(HANDLE pipe)
{
    char buffer[sizeof(SECURITY_DESCRIPTOR) + 2 * SECURITY_MAX_SID_SIZE];
    PSID owner;
    BOOL defaulted;
    DWORD size;

    return GetKernelObjectSecurity(pipe, OWNER_SECURITY_INFORMATION, buffer, sizeof(buffer), &size) &&
           GetSecurityDescriptorOwner(buffer, &owner, &defaulted) && owner &&
           IsWellKnownSid(owner, WinLocalSystemSid);
}

/* Connects and asks about the device of a flow */
static HRESULT engine_connect(EDataFlow flow, HANDLE *pipe, AE_REPLY *reply)
{
    AE_REQUEST request;
    BOOL started = FALSE;
    int tries;
    HRESULT hr;

    for (tries = 0; tries < 50; ++tries)
    {
        *pipe = CreateFileW(AE_PIPE_NAME, GENERIC_READ | FILE_WRITE_DATA, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (*pipe != INVALID_HANDLE_VALUE)
            break;
        if (GetLastError() == ERROR_PIPE_BUSY)
        {
            WaitNamedPipeW(AE_PIPE_NAME, 200);
            continue;
        }
        if (GetLastError() != ERROR_FILE_NOT_FOUND)
            break;
        if (!started)
        {
            started = TRUE;
            start_service();
        }
        Sleep(20);
    }
    if (*pipe == INVALID_HANDLE_VALUE)
    {
        WARN("No audio engine (%u)\n", GetLastError());
        return AUDCLNT_E_SERVICE_NOT_RUNNING;
    }
    if (!is_engine(*pipe))
    {
        ERR("The audio engine's pipe isn't from the audio engine\n");
        CloseHandle(*pipe);
        *pipe = INVALID_HANDLE_VALUE;
        return AUDCLNT_E_SERVICE_NOT_RUNNING;
    }

    memset(&request, 0, sizeof(request));
    request.Op = AeHello;
    request.Index = GetCurrentProcessId();
    request.Session.Flow = flow == eCapture ? AE_FLOW_CAPTURE : AE_FLOW_RENDER;
    hr = engine_request(*pipe, &request, reply);
    if (hr == AUDCLNT_E_SERVICE_NOT_RUNNING)
    {
        CloseHandle(*pipe);
        *pipe = INVALID_HANDLE_VALUE;
    }
    return hr;
}

/* Requests that don't belong to a stream */
static HRESULT control_request(AE_REQUEST *request, AE_REPLY *reply)
{
    HRESULT hr = AUDCLNT_E_SERVICE_NOT_RUNNING;
    int tries;

    EnterCriticalSection(&control_lock);
    for (tries = 0; tries < 2 && hr == AUDCLNT_E_SERVICE_NOT_RUNNING; ++tries)
    {
        if (control_pipe == INVALID_HANDLE_VALUE)
        {
            engine_connect(eRender, &control_pipe, reply);
            if (control_pipe == INVALID_HANDLE_VALUE)
                break;
        }
        hr = engine_request(control_pipe, request, reply);
        if (hr == AUDCLNT_E_SERVICE_NOT_RUNNING)
        {
            CloseHandle(control_pipe);
            control_pipe = INVALID_HANDLE_VALUE;
        }
    }
    LeaveCriticalSection(&control_lock);
    return hr;
}

/* OBJECTS ********************************************************************/

typedef struct ACImpl ACImpl;

typedef struct SessionWrapper
{
    IAudioSessionControl2 IAudioSessionControl2_iface;
    IChannelAudioVolume IChannelAudioVolume_iface;
    ISimpleAudioVolume ISimpleAudioVolume_iface;
    IAudioMeterInformation IAudioMeterInformation_iface;
    LONG ref;
    BOOL device;                        /* Only the meter, of the whole device */
    AE_SESSION_INFO key;                /* Only Guid, Pid and Flow */
} SessionWrapper;

struct ACImpl
{
    IAudioClient IAudioClient_iface;
    IAudioRenderClient IAudioRenderClient_iface;
    IAudioCaptureClient IAudioCaptureClient_iface;
    IAudioClock IAudioClock_iface;
    IAudioClock2 IAudioClock2_iface;
    IAudioStreamVolume IAudioStreamVolume_iface;

    LONG ref;
    IMMDevice *parent;
    IUnknown *marshal;
    CRITICAL_SECTION lock;

    HANDLE pipe;
    EDataFlow flow;                     /* Of the device */
    BOOL recording;                     /* Also true for loopback */
    UINT32 engine_rate, engine_period;
    BOOL surround;                      /* The user wants virtual surround */

    BOOL initted, playing;
    DWORD flags;
    HANDLE event;
    WAVEFORMATEX *fmt;
    enum sample_type type;
    float vols[MAX_CHANNELS];
    float down[AE_CHANNELS][MAX_CHANNELS];
    UINT32 ring_channels;               /* AE_CHANNELS, or AE_SURROUND */
    BYTE place[MAX_CHANNELS];           /* AE_SURROUND: where each channel of the program goes */

    UINT32 bufsize_frames, period_frames;
    UINT32 ring_frames;
    AE_RING *ring;
    LONG64 ring_base;                   /* Ring position of the last Reset */
    UINT64 written;                     /* Playing: frames of the program since then */
    UINT64 last_position;
    struct resampler *resampler;

    BYTE *tmp;                          /* What GetBuffer hands out */
    float *mix;                         /* One buffer at the rate of the engine */
    UINT32 mix_frames;
    UINT32 locked;                      /* Frames of the open GetBuffer */
    UINT32 packet;                      /* Recording: frames ready in tmp */
    UINT64 packet_position;
    LONG lost;
    BOOL discontinuity;

    GUID session;
};

typedef struct SessionManager
{
    IAudioSessionManager2 IAudioSessionManager2_iface;
    LONG ref;
    IMMDevice *device;
    ULONG flow;
} SessionManager;

typedef struct SessionEnumerator
{
    IAudioSessionEnumerator IAudioSessionEnumerator_iface;
    LONG ref;
    UINT count;
    AE_SESSION_INFO keys[1];
} SessionEnumerator;

static const IAudioSessionControl2Vtbl SessionControl2_Vtbl;
static const ISimpleAudioVolumeVtbl SimpleAudioVolume_Vtbl;
static const IChannelAudioVolumeVtbl ChannelAudioVolume_Vtbl;
static const IAudioMeterInformationVtbl AudioMeter_Vtbl;

#define IMPL(type, field) \
    static inline type *type##_from_##field(field *iface) \
    { return CONTAINING_RECORD(iface, type, field##_iface); }

IMPL(ACImpl, IAudioClient)
IMPL(ACImpl, IAudioRenderClient)
IMPL(ACImpl, IAudioCaptureClient)
IMPL(ACImpl, IAudioClock)
IMPL(ACImpl, IAudioClock2)
IMPL(ACImpl, IAudioStreamVolume)
IMPL(SessionWrapper, IAudioSessionControl2)
IMPL(SessionWrapper, IChannelAudioVolume)
IMPL(SessionWrapper, ISimpleAudioVolume)
IMPL(SessionWrapper, IAudioMeterInformation)
IMPL(SessionManager, IAudioSessionManager2)
IMPL(SessionEnumerator, IAudioSessionEnumerator)

static SessionWrapper *session_wrapper_create(const AE_SESSION_INFO *key)
{
    SessionWrapper *ret = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*ret));

    if (!ret) return NULL;
    ret->IAudioSessionControl2_iface.lpVtbl = &SessionControl2_Vtbl;
    ret->ISimpleAudioVolume_iface.lpVtbl = &SimpleAudioVolume_Vtbl;
    ret->IAudioMeterInformation_iface.lpVtbl = &AudioMeter_Vtbl;
    ret->IChannelAudioVolume_iface.lpVtbl = &ChannelAudioVolume_Vtbl;
    ret->ref = 1;
    ret->key.Guid = key->Guid;
    ret->key.Pid = key->Pid;
    ret->key.Flow = key->Flow;
    return ret;
}

/* FORMATS ********************************************************************/

static DWORD get_channel_mask(unsigned int channels)
{
    switch (channels)
    {
    case 1: return KSAUDIO_SPEAKER_MONO;
    case 2: return KSAUDIO_SPEAKER_STEREO;
    case 3: return KSAUDIO_SPEAKER_STEREO | SPEAKER_LOW_FREQUENCY;
    case 4: return KSAUDIO_SPEAKER_QUAD;
    case 5: return KSAUDIO_SPEAKER_QUAD | SPEAKER_LOW_FREQUENCY;
    case 6: return KSAUDIO_SPEAKER_5POINT1;
    case 7: return KSAUDIO_SPEAKER_5POINT1 | SPEAKER_BACK_CENTER;
    case 8: return KSAUDIO_SPEAKER_7POINT1_SURROUND;
    }
    return 0;
}

static BOOL get_sample_type(const WAVEFORMATEX *fmt, enum sample_type *type)
{
    const WAVEFORMATEXTENSIBLE *fmtex = (const WAVEFORMATEXTENSIBLE *)fmt;
    BOOL ext = fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE;

    if (fmt->wFormatTag == WAVE_FORMAT_PCM ||
        (ext && IsEqualGUID(&fmtex->SubFormat, &KSDATAFORMAT_SUBTYPE_PCM)))
    {
        switch (fmt->wBitsPerSample)
        {
        case 8:  *type = SAMPLE_U8;  return TRUE;
        case 16: *type = SAMPLE_S16; return TRUE;
        case 24: *type = SAMPLE_S24; return TRUE;
        case 32: *type = SAMPLE_S32; return TRUE;
        }
    }
    else if (fmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT ||
             (ext && IsEqualGUID(&fmtex->SubFormat, &KSDATAFORMAT_SUBTYPE_IEEE_FLOAT)))
    {
        switch (fmt->wBitsPerSample)
        {
        case 32: *type = SAMPLE_F32; return TRUE;
        case 64: *type = SAMPLE_F64; return TRUE;
        }
    }
    return FALSE;
}

static HRESULT check_format(const WAVEFORMATEX *fmt, enum sample_type *type)
{
    if (fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE)
    {
        if (fmt->cbSize < sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX))
            return E_INVALIDARG;
        if (!fmt->nAvgBytesPerSec || !fmt->nBlockAlign ||
            ((const WAVEFORMATEXTENSIBLE *)fmt)->Samples.wValidBitsPerSample > fmt->wBitsPerSample)
            return E_INVALIDARG;
    }
    if (!get_sample_type(fmt, type) ||
        !fmt->nChannels || fmt->nChannels > MAX_CHANNELS ||
        fmt->nSamplesPerSec < 4000 || fmt->nSamplesPerSec > 384000 ||
        fmt->nBlockAlign != fmt->nChannels * fmt->wBitsPerSample / 8)
        return AUDCLNT_E_UNSUPPORTED_FORMAT;
    return S_OK;
}

static WAVEFORMATEX *clone_format(const WAVEFORMATEX *fmt)
{
    size_t size = fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE ? sizeof(WAVEFORMATEXTENSIBLE) : sizeof(WAVEFORMATEX);
    WAVEFORMATEX *ret = CoTaskMemAlloc(size);

    if (!ret) return NULL;
    memcpy(ret, fmt, size);
    ret->cbSize = size - sizeof(WAVEFORMATEX);
    return ret;
}

static WAVEFORMATEX *create_mix_format(UINT32 rate, UINT channels)
{
    WAVEFORMATEXTENSIBLE *fmt = CoTaskMemAlloc(sizeof(*fmt));

    if (!fmt) return NULL;
    fmt->Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    fmt->Format.nChannels = channels;
    fmt->Format.nSamplesPerSec = rate;
    fmt->Format.wBitsPerSample = 32;
    fmt->Format.nBlockAlign = channels * sizeof(float);
    fmt->Format.nAvgBytesPerSec = rate * fmt->Format.nBlockAlign;
    fmt->Format.cbSize = sizeof(*fmt) - sizeof(WAVEFORMATEX);
    fmt->Samples.wValidBitsPerSample = 32;
    fmt->dwChannelMask = channels == AE_SURROUND ? KSAUDIO_SPEAKER_7POINT1_SURROUND : KSAUDIO_SPEAKER_STEREO;
    fmt->SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
    return &fmt->Format;
}

/* What programs are told the device has. With virtual surround on, games
   should send everything they have. */
static UINT mix_channels(ACImpl *This)
{
    return This->surround && This->flow == eRender ? AE_SURROUND : AE_CHANNELS;
}

/* Where the channels of the program go in the ring with eight channels */
static void init_places(ACImpl *This)
{
    static const struct { DWORD speaker; BYTE place; } places[] =
    {
        { SPEAKER_FRONT_LEFT, 0 },
        { SPEAKER_FRONT_RIGHT, 1 },
        { SPEAKER_FRONT_CENTER, 2 },
        { SPEAKER_LOW_FREQUENCY, 3 },
        { SPEAKER_BACK_LEFT, 4 },
        { SPEAKER_BACK_RIGHT, 5 },
        { SPEAKER_FRONT_LEFT_OF_CENTER, 0 },
        { SPEAKER_FRONT_RIGHT_OF_CENTER, 1 },
        { SPEAKER_BACK_CENTER, AE_SURROUND },   /* Half to each side of the back */
        { SPEAKER_SIDE_LEFT, 6 },
        { SPEAKER_SIDE_RIGHT, 7 },
    };
    UINT channels = This->fmt->nChannels, channel = 0, i;
    DWORD mask = 0;

    for (i = 0; i < MAX_CHANNELS; ++i)
        This->place[i] = AE_SURROUND + 1;       /* Not heard */

    if (This->fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE)
        mask = ((WAVEFORMATEXTENSIBLE *)This->fmt)->dwChannelMask;
    if (!mask)
        mask = get_channel_mask(channels);

    for (i = 0; i < ARRAY_SIZE(places) && channel < channels; ++i)
    {
        if (mask & places[i].speaker)
            This->place[channel++] = places[i].place;
    }
}

/* How much of each channel of the program goes to the left and right speaker */
static void init_down_mix(ACImpl *This)
{
    static const struct { DWORD speaker; float left, right; } places[] =
    {
        { SPEAKER_FRONT_LEFT, 1.f, 0.f },
        { SPEAKER_FRONT_RIGHT, 0.f, 1.f },
        { SPEAKER_FRONT_CENTER, .7071f, .7071f },
        { SPEAKER_LOW_FREQUENCY, .5f, .5f },
        { SPEAKER_BACK_LEFT, .7071f, 0.f },
        { SPEAKER_BACK_RIGHT, 0.f, .7071f },
        { SPEAKER_FRONT_LEFT_OF_CENTER, .9f, .4f },
        { SPEAKER_FRONT_RIGHT_OF_CENTER, .4f, .9f },
        { SPEAKER_BACK_CENTER, .5f, .5f },
        { SPEAKER_SIDE_LEFT, .7071f, 0.f },
        { SPEAKER_SIDE_RIGHT, 0.f, .7071f },
    };
    UINT channels = This->fmt->nChannels, channel = 0, i;
    DWORD mask = 0;

    if (channels == 1)
    {
        This->down[0][0] = This->down[1][0] = 1.f;
        return;
    }

    if (This->fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE)
        mask = ((WAVEFORMATEXTENSIBLE *)This->fmt)->dwChannelMask;
    if (!mask)
        mask = get_channel_mask(channels);

    for (i = 0; i < ARRAY_SIZE(places) && channel < channels; ++i)
    {
        if (!(mask & places[i].speaker)) continue;
        This->down[0][channel] = places[i].left;
        This->down[1][channel] = places[i].right;
        ++channel;
    }
}

static inline float load_sample(const BYTE *data, enum sample_type type)
{
    switch (type)
    {
    case SAMPLE_U8:  return (*data - 128) / 128.f;
    case SAMPLE_S16: return *(const SHORT *)data / 32768.f;
    case SAMPLE_S24: return (INT)((UINT)data[0] << 8 | (UINT)data[1] << 16 | (UINT)data[2] << 24) / 2147483648.f;
    case SAMPLE_S32: return *(const INT *)data / 2147483648.f;
    case SAMPLE_F32: return *(const float *)data;
    case SAMPLE_F64: return (float)*(const double *)data;
    }
    return 0.f;
}

static inline void store_sample(BYTE *data, enum sample_type type, float value)
{
    double full;
    INT whole;

    if (type == SAMPLE_F32) { *(float *)data = value; return; }
    if (type == SAMPLE_F64) { *(double *)data = value; return; }

    if (!(value > -1.f)) value = -1.f;
    if (value > 1.f) value = 1.f;
    full = value * 2147483647.0;
    whole = (INT)full;
    switch (type)
    {
    case SAMPLE_U8:  *data = (BYTE)((whole >> 24) + 128); break;
    case SAMPLE_S16: *(SHORT *)data = (SHORT)(whole >> 16); break;
    case SAMPLE_S24: data[0] = whole >> 8; data[1] = whole >> 16; data[2] = whole >> 24; break;
    default:         *(INT *)data = whole; break;
    }
}

static void silence_buffer(ACImpl *This, BYTE *buffer, UINT32 frames)
{
    memset(buffer, This->type == SAMPLE_U8 ? 128 : 0, frames * This->fmt->nBlockAlign);
}

/* Program to float in the channels of the ring */
static void convert_in(ACImpl *This, const BYTE *src, float *dst, UINT32 frames)
{
    UINT size = This->fmt->wBitsPerSample / 8, channels = This->fmt->nChannels, c;
    float value, left, right;

    if (This->ring_channels == AE_SURROUND)
    {
        memset(dst, 0, (SIZE_T)frames * AE_SURROUND * sizeof(float));
        for (; frames; --frames, dst += AE_SURROUND)
        {
            for (c = 0; c < channels; ++c, src += size)
            {
                value = load_sample(src, This->type) * This->vols[c];
                if (This->place[c] < AE_SURROUND)
                {
                    dst[This->place[c]] += value;
                }
                else if (This->place[c] == AE_SURROUND)
                {
                    dst[4] += value * .7071f;
                    dst[5] += value * .7071f;
                }
            }
        }
        return;
    }

    while (frames--)
    {
        left = right = 0.f;
        for (c = 0; c < channels; ++c, src += size)
        {
            value = load_sample(src, This->type) * This->vols[c];
            left += value * This->down[0][c];
            right += value * This->down[1][c];
        }
        *dst++ = left;
        *dst++ = right;
    }
}

/* Stereo float to program */
static void convert_out(ACImpl *This, const float *src, BYTE *dst, UINT32 frames)
{
    UINT size = This->fmt->wBitsPerSample / 8, channels = This->fmt->nChannels, c;
    float value;

    while (frames--)
    {
        for (c = 0; c < channels; ++c, dst += size)
        {
            if (channels == 1)
                value = (src[0] + src[1]) * .5f;
            else
                value = c < AE_CHANNELS ? src[c] : 0.f;
            store_sample(dst, This->type, value * This->vols[c]);
        }
        src += AE_CHANNELS;
    }
}

/* THE RING *******************************************************************/

static void ring_put(ACImpl *This, const float *data, UINT32 frames)
{
    LONG64 write = This->ring->Write;
    UINT32 index = (UINT32)(write % This->ring_frames), first;

    first = min(frames, This->ring_frames - index);
    memcpy((float *)This->ring->Data + index * This->ring_channels, data, first * This->ring_channels * sizeof(float));
    memcpy((float *)This->ring->Data, data + first * This->ring_channels, (frames - first) * This->ring_channels * sizeof(float));
    MemoryBarrier();
    This->ring->Write = write + frames;
}

static void ring_get(ACImpl *This, float *data, UINT32 frames)
{
    LONG64 read = This->ring->Read;
    UINT32 index = (UINT32)(read % This->ring_frames), first;

    MemoryBarrier();
    first = min(frames, This->ring_frames - index);
    memcpy(data, (float *)This->ring->Data + index * This->ring_channels, first * This->ring_channels * sizeof(float));
    memcpy(data + first * This->ring_channels, (float *)This->ring->Data, (frames - first) * This->ring_channels * sizeof(float));
    MemoryBarrier();
    This->ring->Read = read + frames;
}

/* Frames in the ring, at the rate of the engine */
static UINT32 ring_held(ACImpl *This)
{
    LONG64 read = This->ring->Read, held;

    if (!This->recording && This->ring->Flush > read)
        read = This->ring->Flush;
    held = This->ring->Write - read;
    if (held < 0) held = 0;
    return (UINT32)min(held, This->ring_frames);
}

static UINT32 to_program_frames(ACImpl *This, UINT64 frames, BOOL up)
{
    if (This->fmt->nSamplesPerSec == This->engine_rate)
        return (UINT32)frames;
    return (UINT32)((frames * This->fmt->nSamplesPerSec + (up ? This->engine_rate - 1 : 0)) / This->engine_rate);
}

/* Playing: what the program wrote and the engine didn't take yet */
static UINT32 get_padding(ACImpl *This)
{
    UINT32 held = to_program_frames(This, ring_held(This), TRUE);

    return min(held, This->bufsize_frames);
}

/* Recording: turns what came in into whole packets of the program */
static void fetch_packet(ACImpl *This)
{
    UINT32 held, chunk;
    LONG lost;

    if (This->packet)
        return;

    lost = This->ring->Lost;
    if (lost != This->lost)
    {
        This->lost = lost;
        This->discontinuity = TRUE;
    }

    if (!This->resampler)
    {
        held = ring_held(This);
        if (held < This->period_frames)
            return;
        ring_get(This, This->mix, This->period_frames);
        convert_out(This, This->mix, This->tmp, This->period_frames);
        This->packet = This->period_frames;
        return;
    }

    while (This->mix_frames < This->period_frames)
    {
        This->mix_frames += resampler_process(This->resampler, This->mix + This->mix_frames * AE_CHANNELS,
                                              This->period_frames - This->mix_frames);
        if (This->mix_frames == This->period_frames)
            break;
        /* Not in one line: min() would read the counters twice, and more can come in between */
        held = ring_held(This);
        chunk = min(held, This->engine_period);
        if (!chunk)
            return;
        ring_get(This, resampler_input(This->resampler), chunk);
        This->resampler->held += chunk;
    }
    convert_out(This, This->mix, This->tmp, This->period_frames);
    This->packet = This->period_frames;
    This->mix_frames = 0;
}

/* STREAMS ********************************************************************/

static HRESULT stream_command(ACImpl *This, ULONG op, HANDLE event)
{
    AE_REQUEST request;
    AE_REPLY reply;

    memset(&request, 0, sizeof(request));
    request.Op = op;
    request.Event = (ULONG64)(ULONG_PTR)event;
    return engine_request(This->pipe, &request, &reply);
}

static HRESULT WINAPI AudioClient_QueryInterface(IAudioClient *iface, REFIID riid, void **ppv)
{
    ACImpl *This = ACImpl_from_IAudioClient(iface);

    TRACE("(%p)->(%s, %p)\n", iface, debugstr_guid(riid), ppv);

    if (!ppv)
        return E_POINTER;
    *ppv = NULL;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IAudioClient))
        *ppv = iface;
    else if (IsEqualIID(riid, &IID_IMarshal))
        return IUnknown_QueryInterface(This->marshal, riid, ppv);
    if (*ppv)
    {
        IUnknown_AddRef((IUnknown *)*ppv);
        return S_OK;
    }
    WARN("Unknown interface %s\n", debugstr_guid(riid));
    return E_NOINTERFACE;
}

static ULONG WINAPI AudioClient_AddRef(IAudioClient *iface)
{
    return InterlockedIncrement(&ACImpl_from_IAudioClient(iface)->ref);
}

static ULONG WINAPI AudioClient_Release(IAudioClient *iface)
{
    ACImpl *This = ACImpl_from_IAudioClient(iface);
    ULONG ref = InterlockedDecrement(&This->ref);

    if (!ref)
    {
        /* This ends the stream in the engine */
        CloseHandle(This->pipe);
        if (This->ring)
            UnmapViewOfFile(This->ring);
        resampler_destroy(This->resampler);
        HeapFree(GetProcessHeap(), 0, This->tmp);
        HeapFree(GetProcessHeap(), 0, This->mix);
        CoTaskMemFree(This->fmt);
        IMMDevice_Release(This->parent);
        IUnknown_Release(This->marshal);
        DeleteCriticalSection(&This->lock);
        HeapFree(GetProcessHeap(), 0, This);
    }
    return ref;
}

static HRESULT WINAPI AudioClient_Initialize(IAudioClient *iface, AUDCLNT_SHAREMODE mode, DWORD flags,
        REFERENCE_TIME duration, REFERENCE_TIME period, const WAVEFORMATEX *fmt, const GUID *sessionguid)
{
    ACImpl *This = ACImpl_from_IAudioClient(iface);
    AE_REQUEST request;
    AE_REPLY reply;
    enum sample_type type;
    UINT32 mix_frames, i;
    HRESULT hr;

    TRACE("(%p)->(%x, %x, %s, %s, %p, %s)\n", This, mode, flags, wine_dbgstr_longlong(duration),
          wine_dbgstr_longlong(period), fmt, debugstr_guid(sessionguid));

    if (!fmt)
        return E_POINTER;
    if (mode != AUDCLNT_SHAREMODE_SHARED && mode != AUDCLNT_SHAREMODE_EXCLUSIVE)
        return AUDCLNT_E_NOT_INITIALIZED;
    if (flags & ~(AUDCLNT_STREAMFLAGS_CROSSPROCESS |
                  AUDCLNT_STREAMFLAGS_LOOPBACK |
                  AUDCLNT_STREAMFLAGS_EVENTCALLBACK |
                  AUDCLNT_STREAMFLAGS_NOPERSIST |
                  AUDCLNT_STREAMFLAGS_RATEADJUST |
                  AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY |
                  AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                  AUDCLNT_SESSIONFLAGS_EXPIREWHENUNOWNED |
                  AUDCLNT_SESSIONFLAGS_DISPLAY_HIDE |
                  AUDCLNT_SESSIONFLAGS_DISPLAY_HIDEWHENEXPIRED))
        return E_INVALIDARG;
    if (mode == AUDCLNT_SHAREMODE_EXCLUSIVE)
        return AUDCLNT_E_EXCLUSIVE_MODE_NOT_ALLOWED;
    if ((flags & AUDCLNT_STREAMFLAGS_LOOPBACK) && This->flow != eRender)
        return AUDCLNT_E_WRONG_ENDPOINT_TYPE;

    hr = check_format(fmt, &type);
    if (FAILED(hr))
        return hr;

    duration = max(duration, 3 * PERIOD_TIME);
    duration = min(duration, MAXIMUM_TIME);

    EnterCriticalSection(&This->lock);

    if (This->initted)
    {
        LeaveCriticalSection(&This->lock);
        return AUDCLNT_E_ALREADY_INITIALIZED;
    }

    hr = E_OUTOFMEMORY;
    This->recording = This->flow == eCapture || (flags & AUDCLNT_STREAMFLAGS_LOOPBACK);
    This->type = type;
    This->flags = flags;
    CoTaskMemFree(This->fmt);
    This->fmt = clone_format(fmt);
    if (!This->fmt)
        goto done;
    for (i = 0; i < MAX_CHANNELS; ++i)
        This->vols[i] = 1.f;
    init_down_mix(This);

    /* The engine turns more than two channels into surround sound for
       headphones, or into stereo when the user doesn't want that */
    This->ring_channels = AE_CHANNELS;
    if (!This->recording && fmt->nChannels > AE_CHANNELS)
    {
        This->ring_channels = AE_SURROUND;
        init_places(This);
    }

    This->period_frames = MulDiv(fmt->nSamplesPerSec, PERIOD_TIME, 10000000);
    This->bufsize_frames = (UINT32)((duration * fmt->nSamplesPerSec + 9999999) / 10000000);

    /* Room for everything at the other rate, with some to spare for rounding */
    mix_frames = (UINT32)((UINT64)This->bufsize_frames * This->engine_rate / fmt->nSamplesPerSec) + 64;
    This->ring_frames = mix_frames;

    HeapFree(GetProcessHeap(), 0, This->tmp);
    HeapFree(GetProcessHeap(), 0, This->mix);
    This->tmp = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (SIZE_T)This->bufsize_frames * fmt->nBlockAlign);
    This->mix = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                          (SIZE_T)max(mix_frames, This->bufsize_frames) * This->ring_channels * sizeof(float));
    if (!This->tmp || !This->mix)
        goto done;

    if (fmt->nSamplesPerSec != This->engine_rate && !This->resampler)
    {
        if (This->recording)
            This->resampler = resampler_create(This->engine_rate, fmt->nSamplesPerSec, This->engine_period,
                                               This->ring_channels);
        else
            This->resampler = resampler_create(fmt->nSamplesPerSec, This->engine_rate, This->bufsize_frames,
                                               This->ring_channels);
        if (!This->resampler)
            goto done;
    }

    if (sessionguid)
        This->session = *sessionguid;

    memset(&request, 0, sizeof(request));
    request.Op = AeOpenStream;
    request.Frames = This->ring_frames;
    request.Channels = This->ring_channels;
    request.Loopback = (flags & AUDCLNT_STREAMFLAGS_LOOPBACK) != 0;
    request.Session.Guid = This->session;
    request.Session.Flow = This->flow == eCapture ? AE_FLOW_CAPTURE : AE_FLOW_RENDER;
    hr = engine_request(This->pipe, &request, &reply);
    if (reply.Section && hr != AUDCLNT_E_SERVICE_NOT_RUNNING)
    {
        HANDLE section = (HANDLE)(ULONG_PTR)reply.Section;

        if (SUCCEEDED(hr))
        {
            This->ring = MapViewOfFile(section, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, 0);
            if (!This->ring)
                hr = E_OUTOFMEMORY;
        }
        CloseHandle(section);
    }
    if (SUCCEEDED(hr))
        This->initted = TRUE;

done:
    if (FAILED(hr))
    {
        WARN("failed: %08x\n", hr);
        resampler_destroy(This->resampler);
        This->resampler = NULL;
    }
    LeaveCriticalSection(&This->lock);
    return hr;
}

static HRESULT WINAPI AudioClient_GetBufferSize(IAudioClient *iface, UINT32 *frames)
{
    ACImpl *This = ACImpl_from_IAudioClient(iface);

    if (!frames)
        return E_POINTER;
    if (!This->initted)
        return AUDCLNT_E_NOT_INITIALIZED;
    *frames = This->bufsize_frames;
    return S_OK;
}

static HRESULT WINAPI AudioClient_GetStreamLatency(IAudioClient *iface, REFERENCE_TIME *latency)
{
    ACImpl *This = ACImpl_from_IAudioClient(iface);

    if (!latency)
        return E_POINTER;
    if (!This->initted)
        return AUDCLNT_E_NOT_INITIALIZED;
    *latency = 5 * PERIOD_TIME;
    return S_OK;
}

static HRESULT WINAPI AudioClient_GetCurrentPadding(IAudioClient *iface, UINT32 *numpad)
{
    ACImpl *This = ACImpl_from_IAudioClient(iface);

    if (!numpad)
        return E_POINTER;
    if (!This->initted)
        return AUDCLNT_E_NOT_INITIALIZED;

    EnterCriticalSection(&This->lock);
    if (This->recording)
    {
        UINT32 held;

        fetch_packet(This);
        held = This->packet + to_program_frames(This, ring_held(This), FALSE);
        *numpad = min(held, This->bufsize_frames);
    }
    else
    {
        *numpad = get_padding(This);
    }
    LeaveCriticalSection(&This->lock);
    return S_OK;
}

static HRESULT WINAPI AudioClient_IsFormatSupported(IAudioClient *iface, AUDCLNT_SHAREMODE mode,
        const WAVEFORMATEX *fmt, WAVEFORMATEX **out)
{
    ACImpl *This = ACImpl_from_IAudioClient(iface);
    enum sample_type type;
    HRESULT hr;

    TRACE("(%p)->(%x, %p, %p)\n", This, mode, fmt, out);

    if (!fmt || (mode == AUDCLNT_SHAREMODE_SHARED && !out))
        return E_POINTER;
    if (out)
        *out = NULL;
    if (mode == AUDCLNT_SHAREMODE_EXCLUSIVE)
        return AUDCLNT_E_EXCLUSIVE_MODE_NOT_ALLOWED;
    if (mode != AUDCLNT_SHAREMODE_SHARED)
        return E_INVALIDARG;

    hr = check_format(fmt, &type);
    if (hr == E_INVALIDARG)
        return hr;
    if (hr == S_OK && fmt->nSamplesPerSec == This->engine_rate &&
        (fmt->nChannels == AE_CHANNELS || fmt->nChannels == mix_channels(This)))
        return S_OK;

    *out = create_mix_format(This->engine_rate, mix_channels(This));
    return *out ? S_FALSE : E_OUTOFMEMORY;
}

static HRESULT WINAPI AudioClient_GetMixFormat(IAudioClient *iface, WAVEFORMATEX **fmt)
{
    ACImpl *This = ACImpl_from_IAudioClient(iface);

    if (!fmt)
        return E_POINTER;
    *fmt = create_mix_format(This->engine_rate, mix_channels(This));
    return *fmt ? S_OK : E_OUTOFMEMORY;
}

static HRESULT WINAPI AudioClient_GetDevicePeriod(IAudioClient *iface, REFERENCE_TIME *defperiod,
        REFERENCE_TIME *minperiod)
{
    if (!defperiod && !minperiod)
        return E_POINTER;
    if (defperiod)
        *defperiod = PERIOD_TIME;
    if (minperiod)
        *minperiod = MINIMUM_PERIOD;
    return S_OK;
}

static HRESULT WINAPI AudioClient_Start(IAudioClient *iface)
{
    ACImpl *This = ACImpl_from_IAudioClient(iface);
    HRESULT hr;

    TRACE("(%p)\n", This);

    EnterCriticalSection(&This->lock);
    if (!This->initted)
        hr = AUDCLNT_E_NOT_INITIALIZED;
    else if ((This->flags & AUDCLNT_STREAMFLAGS_EVENTCALLBACK) && !This->event)
        hr = AUDCLNT_E_EVENTHANDLE_NOT_SET;
    else if (This->playing)
        hr = AUDCLNT_E_NOT_STOPPED;
    else
    {
        hr = stream_command(This, AeStart, This->event);
        if (SUCCEEDED(hr))
            This->playing = TRUE;
    }
    LeaveCriticalSection(&This->lock);
    return hr;
}

static HRESULT WINAPI AudioClient_Stop(IAudioClient *iface)
{
    ACImpl *This = ACImpl_from_IAudioClient(iface);
    HRESULT hr;

    TRACE("(%p)\n", This);

    EnterCriticalSection(&This->lock);
    if (!This->initted)
        hr = AUDCLNT_E_NOT_INITIALIZED;
    else if (!This->playing)
        hr = S_FALSE;
    else
    {
        hr = stream_command(This, AeStop, NULL);
        This->playing = FALSE;
    }
    LeaveCriticalSection(&This->lock);
    return hr;
}

static HRESULT WINAPI AudioClient_Reset(IAudioClient *iface)
{
    ACImpl *This = ACImpl_from_IAudioClient(iface);
    HRESULT hr = S_OK;

    TRACE("(%p)\n", This);

    EnterCriticalSection(&This->lock);
    if (!This->initted)
        hr = AUDCLNT_E_NOT_INITIALIZED;
    else if (This->playing)
        hr = AUDCLNT_E_NOT_STOPPED;
    else if (This->locked)
        hr = AUDCLNT_E_BUFFER_OPERATION_PENDING;
    else
    {
        if (This->recording)
        {
            This->ring->Read = This->ring->Write;
            This->packet = 0;
            This->mix_frames = 0;
        }
        else
        {
            This->ring->Flush = This->ring->Write;
        }
        This->ring_base = This->ring->Write;
        This->written = 0;
        This->last_position = 0;
        This->packet_position = 0;
        if (This->resampler)
            resampler_reset(This->resampler);
    }
    LeaveCriticalSection(&This->lock);
    return hr;
}

static HRESULT WINAPI AudioClient_SetEventHandle(IAudioClient *iface, HANDLE event)
{
    ACImpl *This = ACImpl_from_IAudioClient(iface);
    HRESULT hr = S_OK;

    TRACE("(%p)->(%p)\n", This, event);

    if (!event)
        return E_INVALIDARG;

    EnterCriticalSection(&This->lock);
    if (!This->initted)
        hr = AUDCLNT_E_NOT_INITIALIZED;
    else if (!(This->flags & AUDCLNT_STREAMFLAGS_EVENTCALLBACK))
        hr = AUDCLNT_E_EVENTHANDLE_NOT_EXPECTED;
    else if (This->event)
        hr = HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    else
        This->event = event;
    LeaveCriticalSection(&This->lock);
    return hr;
}

static HRESULT WINAPI AudioClient_GetService(IAudioClient *iface, REFIID riid, void **ppv)
{
    ACImpl *This = ACImpl_from_IAudioClient(iface);

    TRACE("(%p)->(%s, %p)\n", This, debugstr_guid(riid), ppv);

    if (!ppv)
        return E_POINTER;
    *ppv = NULL;
    if (!This->initted)
        return AUDCLNT_E_NOT_INITIALIZED;

    if (IsEqualIID(riid, &IID_IAudioRenderClient))
    {
        if (This->recording)
            return AUDCLNT_E_WRONG_ENDPOINT_TYPE;
        *ppv = &This->IAudioRenderClient_iface;
    }
    else if (IsEqualIID(riid, &IID_IAudioCaptureClient))
    {
        if (!This->recording)
            return AUDCLNT_E_WRONG_ENDPOINT_TYPE;
        *ppv = &This->IAudioCaptureClient_iface;
    }
    else if (IsEqualIID(riid, &IID_IAudioClock))
        *ppv = &This->IAudioClock_iface;
    else if (IsEqualIID(riid, &IID_IAudioStreamVolume))
        *ppv = &This->IAudioStreamVolume_iface;
    else if (IsEqualIID(riid, &IID_IAudioSessionControl) || IsEqualIID(riid, &IID_IAudioSessionControl2) ||
             IsEqualIID(riid, &IID_IChannelAudioVolume) || IsEqualIID(riid, &IID_ISimpleAudioVolume))
    {
        AE_SESSION_INFO key;
        SessionWrapper *wrapper;
        HRESULT hr;

        key.Guid = This->session;
        key.Pid = GetCurrentProcessId();
        key.Flow = This->flow == eCapture ? AE_FLOW_CAPTURE : AE_FLOW_RENDER;
        wrapper = session_wrapper_create(&key);
        if (!wrapper)
            return E_OUTOFMEMORY;
        hr = IAudioSessionControl2_QueryInterface(&wrapper->IAudioSessionControl2_iface, riid, ppv);
        IAudioSessionControl2_Release(&wrapper->IAudioSessionControl2_iface);
        return hr;
    }

    if (*ppv)
    {
        IUnknown_AddRef((IUnknown *)*ppv);
        return S_OK;
    }
    FIXME("stub %s\n", debugstr_guid(riid));
    return E_NOINTERFACE;
}

static const IAudioClientVtbl AudioClient_Vtbl =
{
    AudioClient_QueryInterface,
    AudioClient_AddRef,
    AudioClient_Release,
    AudioClient_Initialize,
    AudioClient_GetBufferSize,
    AudioClient_GetStreamLatency,
    AudioClient_GetCurrentPadding,
    AudioClient_IsFormatSupported,
    AudioClient_GetMixFormat,
    AudioClient_GetDevicePeriod,
    AudioClient_Start,
    AudioClient_Stop,
    AudioClient_Reset,
    AudioClient_SetEventHandle,
    AudioClient_GetService
};

/* The other interfaces of a stream live and die with it */
#define STREAM_UNKNOWN(prefix, type, extra)                                             \
static HRESULT WINAPI prefix##_QueryInterface(type *iface, REFIID riid, void **ppv)     \
{                                                                                       \
    ACImpl *This = ACImpl_from_##type(iface);                                           \
    if (!ppv)                                                                           \
        return E_POINTER;                                                               \
    *ppv = NULL;                                                                        \
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_##type))               \
        *ppv = iface;                                                                   \
    else if (IsEqualIID(riid, &IID_IMarshal))                                           \
        return IUnknown_QueryInterface(This->marshal, riid, ppv);                       \
    extra                                                                               \
    if (!*ppv)                                                                          \
        return E_NOINTERFACE;                                                           \
    IUnknown_AddRef((IUnknown *)*ppv);                                                  \
    return S_OK;                                                                        \
}                                                                                       \
static ULONG WINAPI prefix##_AddRef(type *iface)                                        \
{                                                                                       \
    return AudioClient_AddRef(&ACImpl_from_##type(iface)->IAudioClient_iface);          \
}                                                                                       \
static ULONG WINAPI prefix##_Release(type *iface)                                       \
{                                                                                       \
    return AudioClient_Release(&ACImpl_from_##type(iface)->IAudioClient_iface);         \
}

STREAM_UNKNOWN(RenderClient, IAudioRenderClient, )
STREAM_UNKNOWN(CaptureClient, IAudioCaptureClient, )
STREAM_UNKNOWN(AudioClock, IAudioClock,
    else if (IsEqualIID(riid, &IID_IAudioClock2)) *ppv = &This->IAudioClock2_iface;)
STREAM_UNKNOWN(AudioClock2, IAudioClock2,
    else if (IsEqualIID(riid, &IID_IAudioClock)) *ppv = &This->IAudioClock_iface;)
STREAM_UNKNOWN(StreamVolume, IAudioStreamVolume, )

static HRESULT WINAPI RenderClient_GetBuffer(IAudioRenderClient *iface, UINT32 frames, BYTE **data)
{
    ACImpl *This = ACImpl_from_IAudioRenderClient(iface);
    HRESULT hr = S_OK;

    if (!data)
        return E_POINTER;
    *data = NULL;

    EnterCriticalSection(&This->lock);
    if (This->locked)
        hr = AUDCLNT_E_OUT_OF_ORDER;
    else if (frames)
    {
        if (frames > This->bufsize_frames || get_padding(This) + frames > This->bufsize_frames)
            hr = AUDCLNT_E_BUFFER_TOO_LARGE;
        else
        {
            silence_buffer(This, This->tmp, frames);
            This->locked = frames;
            *data = This->tmp;
        }
    }
    else
    {
        *data = This->tmp;
    }
    LeaveCriticalSection(&This->lock);
    return hr;
}

static HRESULT WINAPI RenderClient_ReleaseBuffer(IAudioRenderClient *iface, UINT32 frames, DWORD flags)
{
    ACImpl *This = ACImpl_from_IAudioRenderClient(iface);
    UINT32 count;
    HRESULT hr = S_OK;

    EnterCriticalSection(&This->lock);
    if (!frames)
        This->locked = 0;
    else if (!This->locked)
        hr = AUDCLNT_E_OUT_OF_ORDER;
    else if (frames > This->locked)
        hr = AUDCLNT_E_INVALID_SIZE;
    else
    {
        if (flags & AUDCLNT_BUFFERFLAGS_SILENT)
            silence_buffer(This, This->tmp, frames);

        if (This->resampler)
        {
            convert_in(This, This->tmp, resampler_input(This->resampler), frames);
            This->resampler->held += frames;
            count = resampler_process(This->resampler, This->mix, This->ring_frames - ring_held(This));
        }
        else
        {
            convert_in(This, This->tmp, This->mix, frames);
            count = frames;
        }
        ring_put(This, This->mix, count);
        This->written += frames;
        This->locked = 0;
    }
    LeaveCriticalSection(&This->lock);
    return hr;
}

static const IAudioRenderClientVtbl RenderClient_Vtbl =
{
    RenderClient_QueryInterface,
    RenderClient_AddRef,
    RenderClient_Release,
    RenderClient_GetBuffer,
    RenderClient_ReleaseBuffer
};

static HRESULT WINAPI CaptureClient_GetBuffer(IAudioCaptureClient *iface, BYTE **data, UINT32 *frames,
        DWORD *flags, UINT64 *devpos, UINT64 *qpcpos)
{
    ACImpl *This = ACImpl_from_IAudioCaptureClient(iface);
    LARGE_INTEGER now, freq;
    HRESULT hr = S_OK;

    if (!data)
        return E_POINTER;
    *data = NULL;
    if (!frames || !flags)
        return E_POINTER;

    EnterCriticalSection(&This->lock);
    if (This->locked)
    {
        LeaveCriticalSection(&This->lock);
        return AUDCLNT_E_OUT_OF_ORDER;
    }

    fetch_packet(This);
    *frames = This->packet;
    *flags = 0;
    if (!This->packet)
    {
        hr = AUDCLNT_S_BUFFER_EMPTY;
    }
    else
    {
        *data = This->tmp;
        This->locked = This->packet;
        if (This->discontinuity)
            *flags |= AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY;
        if (devpos)
            *devpos = This->packet_position;
        if (qpcpos)
        {
            /* When the first frame of the packet was recorded */
            QueryPerformanceCounter(&now);
            QueryPerformanceFrequency(&freq);
            *qpcpos = now.QuadPart / freq.QuadPart * 10000000 +
                      now.QuadPart % freq.QuadPart * 10000000 / freq.QuadPart -
                      (UINT64)(This->packet + to_program_frames(This, ring_held(This), FALSE)) *
                      10000000 / This->fmt->nSamplesPerSec;
        }
    }
    LeaveCriticalSection(&This->lock);
    return hr;
}

static HRESULT WINAPI CaptureClient_ReleaseBuffer(IAudioCaptureClient *iface, UINT32 frames)
{
    ACImpl *This = ACImpl_from_IAudioCaptureClient(iface);
    HRESULT hr = S_OK;

    EnterCriticalSection(&This->lock);
    if (!frames)
        This->locked = 0;       /* The same packet comes again */
    else if (!This->locked)
        hr = AUDCLNT_E_OUT_OF_ORDER;
    else if (frames != This->locked)
        hr = AUDCLNT_E_INVALID_SIZE;
    else
    {
        This->packet_position += frames;
        This->packet = 0;
        This->locked = 0;
        This->discontinuity = FALSE;
    }
    LeaveCriticalSection(&This->lock);
    return hr;
}

static HRESULT WINAPI CaptureClient_GetNextPacketSize(IAudioCaptureClient *iface, UINT32 *frames)
{
    ACImpl *This = ACImpl_from_IAudioCaptureClient(iface);

    if (!frames)
        return E_POINTER;
    EnterCriticalSection(&This->lock);
    fetch_packet(This);
    *frames = This->packet;
    LeaveCriticalSection(&This->lock);
    return S_OK;
}

static const IAudioCaptureClientVtbl CaptureClient_Vtbl =
{
    CaptureClient_QueryInterface,
    CaptureClient_AddRef,
    CaptureClient_Release,
    CaptureClient_GetBuffer,
    CaptureClient_ReleaseBuffer,
    CaptureClient_GetNextPacketSize
};

/* Frames of the program that went through the device, and when we looked */
static UINT64 get_position(ACImpl *This, UINT64 *qpctime)
{
    LARGE_INTEGER now, freq;
    LONG64 played, time, passed, read;
    LONG sequence;
    UINT64 ret;

    do
    {
        while ((sequence = This->ring->Sequence) & 1)
            YieldProcessor();
        MemoryBarrier();
        played = This->ring->Played;
        time = This->ring->PlayedTime;
        MemoryBarrier();
    } while (sequence != This->ring->Sequence);

    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);

    if (played < This->ring_base)
        played = This->ring_base;
    if (This->playing && !This->recording && time)
    {
        /* The engine tells us every 10 ms. Go on smoothly in between. */
        read = This->ring->Read;
        passed = (now.QuadPart - time) * This->engine_rate / freq.QuadPart;
        passed = max(0, min(passed, (LONG64)This->engine_period));
        passed = min(played + passed, read);
        played = max(played, passed);
    }

    ret = (UINT64)(played - This->ring_base) * This->fmt->nSamplesPerSec / This->engine_rate;
    if (!This->recording && ret > This->written)
        ret = This->written;
    if (ret < This->last_position)
        ret = This->last_position;
    This->last_position = ret;

    if (qpctime)
        *qpctime = now.QuadPart / freq.QuadPart * 10000000 +
                   now.QuadPart % freq.QuadPart * 10000000 / freq.QuadPart;
    return ret;
}

static HRESULT WINAPI AudioClock_GetFrequency(IAudioClock *iface, UINT64 *freq)
{
    ACImpl *This = ACImpl_from_IAudioClock(iface);

    if (!freq)
        return E_POINTER;
    *freq = (UINT64)This->fmt->nSamplesPerSec * This->fmt->nBlockAlign;
    return S_OK;
}

static HRESULT WINAPI AudioClock_GetPosition(IAudioClock *iface, UINT64 *pos, UINT64 *qpctime)
{
    ACImpl *This = ACImpl_from_IAudioClock(iface);

    if (!pos)
        return E_POINTER;
    EnterCriticalSection(&This->lock);
    *pos = get_position(This, qpctime) * This->fmt->nBlockAlign;
    LeaveCriticalSection(&This->lock);
    return S_OK;
}

static HRESULT WINAPI AudioClock_GetCharacteristics(IAudioClock *iface, DWORD *chars)
{
    if (!chars)
        return E_POINTER;
    *chars = AUDIOCLOCK_CHARACTERISTIC_FIXED_FREQ;
    return S_OK;
}

static const IAudioClockVtbl AudioClock_Vtbl =
{
    AudioClock_QueryInterface,
    AudioClock_AddRef,
    AudioClock_Release,
    AudioClock_GetFrequency,
    AudioClock_GetPosition,
    AudioClock_GetCharacteristics
};

static HRESULT WINAPI AudioClock2_GetDevicePosition(IAudioClock2 *iface, UINT64 *pos, UINT64 *qpctime)
{
    ACImpl *This = ACImpl_from_IAudioClock2(iface);

    if (!pos)
        return E_POINTER;
    EnterCriticalSection(&This->lock);
    *pos = get_position(This, qpctime);
    LeaveCriticalSection(&This->lock);
    return S_OK;
}

static const IAudioClock2Vtbl AudioClock2_Vtbl =
{
    AudioClock2_QueryInterface,
    AudioClock2_AddRef,
    AudioClock2_Release,
    AudioClock2_GetDevicePosition
};

static BOOL valid_volume(float level)
{
    return level >= 0.f && level <= 1.f;
}

static HRESULT WINAPI StreamVolume_GetChannelCount(IAudioStreamVolume *iface, UINT32 *out)
{
    if (!out)
        return E_POINTER;
    *out = ACImpl_from_IAudioStreamVolume(iface)->fmt->nChannels;
    return S_OK;
}

static HRESULT WINAPI StreamVolume_SetChannelVolume(IAudioStreamVolume *iface, UINT32 index, float level)
{
    ACImpl *This = ACImpl_from_IAudioStreamVolume(iface);

    if (!valid_volume(level) || index >= This->fmt->nChannels)
        return E_INVALIDARG;
    This->vols[index] = level;
    return S_OK;
}

static HRESULT WINAPI StreamVolume_GetChannelVolume(IAudioStreamVolume *iface, UINT32 index, float *level)
{
    ACImpl *This = ACImpl_from_IAudioStreamVolume(iface);

    if (!level)
        return E_POINTER;
    if (index >= This->fmt->nChannels)
        return E_INVALIDARG;
    *level = This->vols[index];
    return S_OK;
}

static HRESULT WINAPI StreamVolume_SetAllVolumes(IAudioStreamVolume *iface, UINT32 count, const float *levels)
{
    ACImpl *This = ACImpl_from_IAudioStreamVolume(iface);
    UINT32 i;

    if (!levels)
        return E_POINTER;
    if (count != This->fmt->nChannels)
        return E_INVALIDARG;
    for (i = 0; i < count; ++i)
        if (!valid_volume(levels[i]))
            return E_INVALIDARG;
    memcpy(This->vols, levels, count * sizeof(float));
    return S_OK;
}

static HRESULT WINAPI StreamVolume_GetAllVolumes(IAudioStreamVolume *iface, UINT32 count, float *levels)
{
    ACImpl *This = ACImpl_from_IAudioStreamVolume(iface);

    if (!levels)
        return E_POINTER;
    if (count != This->fmt->nChannels)
        return E_INVALIDARG;
    memcpy(levels, This->vols, count * sizeof(float));
    return S_OK;
}

static const IAudioStreamVolumeVtbl StreamVolume_Vtbl =
{
    StreamVolume_QueryInterface,
    StreamVolume_AddRef,
    StreamVolume_Release,
    StreamVolume_GetChannelCount,
    StreamVolume_SetChannelVolume,
    StreamVolume_GetChannelVolume,
    StreamVolume_SetAllVolumes,
    StreamVolume_GetAllVolumes
};

/* SESSIONS *******************************************************************/

static HRESULT session_request(SessionWrapper *This, ULONG fields, AE_SESSION_INFO *info)
{
    AE_REQUEST request;
    AE_REPLY reply;
    HRESULT hr;

    memset(&request, 0, sizeof(request));
    request.Op = fields ? AeSetSession : AeGetSession;
    request.Fields = fields;
    if (fields)
        request.Session = *info;
    request.Session.Guid = This->key.Guid;
    request.Session.Pid = This->key.Pid;
    request.Session.Flow = This->key.Flow;
    hr = control_request(&request, &reply);
    if (SUCCEEDED(hr))
        *info = reply.Session;
    return hr;
}

static HRESULT WINAPI SessionControl_QueryInterface(IAudioSessionControl2 *iface, REFIID riid, void **ppv)
{
    SessionWrapper *This = SessionWrapper_from_IAudioSessionControl2(iface);

    if (!ppv)
        return E_POINTER;
    *ppv = NULL;
    if (IsEqualIID(riid, &IID_IAudioMeterInformation))
        *ppv = &This->IAudioMeterInformation_iface;
    else if (This->device)
        *ppv = IsEqualIID(riid, &IID_IUnknown) ? iface : NULL;
    else if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IAudioSessionControl) ||
        IsEqualIID(riid, &IID_IAudioSessionControl2))
        *ppv = iface;
    else if (IsEqualIID(riid, &IID_ISimpleAudioVolume))
        *ppv = &This->ISimpleAudioVolume_iface;
    else if (IsEqualIID(riid, &IID_IChannelAudioVolume))
        *ppv = &This->IChannelAudioVolume_iface;
    if (!*ppv)
    {
        WARN("Unknown interface %s\n", debugstr_guid(riid));
        return E_NOINTERFACE;
    }
    InterlockedIncrement(&This->ref);
    return S_OK;
}

static ULONG WINAPI SessionControl_AddRef(IAudioSessionControl2 *iface)
{
    return InterlockedIncrement(&SessionWrapper_from_IAudioSessionControl2(iface)->ref);
}

static ULONG WINAPI SessionControl_Release(IAudioSessionControl2 *iface)
{
    SessionWrapper *This = SessionWrapper_from_IAudioSessionControl2(iface);
    ULONG ref = InterlockedDecrement(&This->ref);

    if (!ref)
        HeapFree(GetProcessHeap(), 0, This);
    return ref;
}

static HRESULT WINAPI SessionControl_GetState(IAudioSessionControl2 *iface, AudioSessionState *state)
{
    AE_SESSION_INFO info;
    HRESULT hr;

    if (!state)
        return NULL_PTR_ERR;
    hr = session_request(SessionWrapper_from_IAudioSessionControl2(iface), 0, &info);
    if (hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND))
    {
        /* The program ended */
        *state = AudioSessionStateExpired;
        return S_OK;
    }
    if (SUCCEEDED(hr))
        *state = info.Active ? AudioSessionStateActive : AudioSessionStateInactive;
    return hr;
}

static HRESULT copy_string(const WCHAR *string, WCHAR **out)
{
    SIZE_T size = (lstrlenW(string) + 1) * sizeof(WCHAR);

    *out = CoTaskMemAlloc(size);
    if (!*out)
        return E_OUTOFMEMORY;
    memcpy(*out, string, size);
    return S_OK;
}

static HRESULT WINAPI SessionControl_GetDisplayName(IAudioSessionControl2 *iface, WCHAR **name)
{
    AE_SESSION_INFO info;
    HRESULT hr;

    if (!name)
        return NULL_PTR_ERR;
    hr = session_request(SessionWrapper_from_IAudioSessionControl2(iface), 0, &info);
    return SUCCEEDED(hr) ? copy_string(info.Name, name) : hr;
}

static HRESULT WINAPI SessionControl_SetDisplayName(IAudioSessionControl2 *iface, const WCHAR *name, const GUID *context)
{
    AE_SESSION_INFO info;

    if (!name)
        return NULL_PTR_ERR;
    memset(&info, 0, sizeof(info));
    lstrcpynW(info.Name, name, AE_NAME_LENGTH);
    return session_request(SessionWrapper_from_IAudioSessionControl2(iface), AE_FIELD_NAME, &info);
}

static HRESULT WINAPI SessionControl_GetIconPath(IAudioSessionControl2 *iface, WCHAR **path)
{
    if (!path)
        return NULL_PTR_ERR;
    return copy_string(L"", path);
}

static HRESULT WINAPI SessionControl_SetIconPath(IAudioSessionControl2 *iface, const WCHAR *path, const GUID *context)
{
    FIXME("(%p)->(%s) - stub\n", iface, debugstr_w(path));
    return path ? S_OK : NULL_PTR_ERR;
}

static HRESULT WINAPI SessionControl_GetGroupingParam(IAudioSessionControl2 *iface, GUID *group)
{
    if (!group)
        return NULL_PTR_ERR;
    *group = GUID_NULL;
    return S_OK;
}

static HRESULT WINAPI SessionControl_SetGroupingParam(IAudioSessionControl2 *iface, const GUID *group, const GUID *context)
{
    FIXME("(%p)->(%s) - stub\n", iface, debugstr_guid(group));
    return group ? S_OK : NULL_PTR_ERR;
}

static HRESULT WINAPI SessionControl_RegisterAudioSessionNotification(IAudioSessionControl2 *iface, IAudioSessionEvents *events)
{
    FIXME("(%p)->(%p) - stub\n", iface, events);
    return events ? S_OK : E_POINTER;
}

static HRESULT WINAPI SessionControl_UnregisterAudioSessionNotification(IAudioSessionControl2 *iface, IAudioSessionEvents *events)
{
    FIXME("(%p)->(%p) - stub\n", iface, events);
    return events ? S_OK : E_POINTER;
}

static HRESULT get_session_id(IAudioSessionControl2 *iface, BOOL instance, WCHAR **id)
{
    SessionWrapper *This = SessionWrapper_from_IAudioSessionControl2(iface);
    WCHAR guid[39], buffer[80];

    if (!id)
        return E_POINTER;
    StringFromGUID2(&This->key.Guid, guid, ARRAY_SIZE(guid));
    wsprintfW(buffer, instance ? L"PawOS|%u|%s|%u" : L"PawOS|%u|%s", This->key.Flow, guid, This->key.Pid);
    return copy_string(buffer, id);
}

static HRESULT WINAPI SessionControl_GetSessionIdentifier(IAudioSessionControl2 *iface, WCHAR **id)
{
    return get_session_id(iface, FALSE, id);
}

static HRESULT WINAPI SessionControl_GetSessionInstanceIdentifier(IAudioSessionControl2 *iface, WCHAR **id)
{
    return get_session_id(iface, TRUE, id);
}

static HRESULT WINAPI SessionControl_GetProcessId(IAudioSessionControl2 *iface, DWORD *pid)
{
    if (!pid)
        return E_POINTER;
    *pid = SessionWrapper_from_IAudioSessionControl2(iface)->key.Pid;
    return S_OK;
}

static HRESULT WINAPI SessionControl_IsSystemSoundsSession(IAudioSessionControl2 *iface)
{
    return S_FALSE;
}

static HRESULT WINAPI SessionControl_SetDuckingPreference(IAudioSessionControl2 *iface, BOOL optout)
{
    TRACE("(%p)->(%d)\n", iface, optout);
    return S_OK;
}

static const IAudioSessionControl2Vtbl SessionControl2_Vtbl =
{
    SessionControl_QueryInterface,
    SessionControl_AddRef,
    SessionControl_Release,
    SessionControl_GetState,
    SessionControl_GetDisplayName,
    SessionControl_SetDisplayName,
    SessionControl_GetIconPath,
    SessionControl_SetIconPath,
    SessionControl_GetGroupingParam,
    SessionControl_SetGroupingParam,
    SessionControl_RegisterAudioSessionNotification,
    SessionControl_UnregisterAudioSessionNotification,
    SessionControl_GetSessionIdentifier,
    SessionControl_GetSessionInstanceIdentifier,
    SessionControl_GetProcessId,
    SessionControl_IsSystemSoundsSession,
    SessionControl_SetDuckingPreference
};

#define SESSION_UNKNOWN(prefix, type)                                                   \
static HRESULT WINAPI prefix##_QueryInterface(type *iface, REFIID riid, void **ppv)     \
{                                                                                       \
    SessionWrapper *This = SessionWrapper_from_##type(iface);                           \
    if (ppv && IsEqualIID(riid, &IID_IUnknown))                                         \
    {                                                                                   \
        *ppv = iface;                                                                   \
        InterlockedIncrement(&This->ref);                                               \
        return S_OK;                                                                    \
    }                                                                                   \
    return SessionControl_QueryInterface(&This->IAudioSessionControl2_iface, riid, ppv);\
}                                                                                       \
static ULONG WINAPI prefix##_AddRef(type *iface)                                        \
{                                                                                       \
    return SessionControl_AddRef(&SessionWrapper_from_##type(iface)->IAudioSessionControl2_iface);  \
}                                                                                       \
static ULONG WINAPI prefix##_Release(type *iface)                                       \
{                                                                                       \
    return SessionControl_Release(&SessionWrapper_from_##type(iface)->IAudioSessionControl2_iface); \
}

SESSION_UNKNOWN(SimpleVolume, ISimpleAudioVolume)
SESSION_UNKNOWN(ChannelVolume, IChannelAudioVolume)
SESSION_UNKNOWN(Meter, IAudioMeterInformation)

/* How loud a program is now, after its volume, or the whole device */
static HRESULT get_peaks(IAudioMeterInformation *iface, float *peaks)
{
    SessionWrapper *This = SessionWrapper_from_IAudioMeterInformation(iface);
    AE_SESSION_INFO info;
    HRESULT hr;

    if (This->device)
    {
        AE_REQUEST request;
        AE_REPLY reply;

        memset(&request, 0, sizeof(request));
        request.Op = AeGetDevice;
        request.Device.Id = This->key.Guid;
        hr = control_request(&request, &reply);
        memcpy(info.Peak, reply.Device.Peak, sizeof(info.Peak));
    }
    else
    {
        hr = session_request(This, 0, &info);
    }
    if (SUCCEEDED(hr))
        memcpy(peaks, info.Peak, sizeof(info.Peak));
    return hr;
}

static HRESULT WINAPI Meter_GetPeakValue(IAudioMeterInformation *iface, float *peak)
{
    float peaks[AE_CHANNELS];
    HRESULT hr;

    if (!peak)
        return E_POINTER;
    hr = get_peaks(iface, peaks);
    if (SUCCEEDED(hr))
        *peak = max(peaks[0], peaks[1]);
    return hr;
}

static HRESULT WINAPI Meter_GetMeteringChannelCount(IAudioMeterInformation *iface, UINT *count)
{
    if (!count)
        return E_POINTER;
    *count = AE_CHANNELS;
    return S_OK;
}

static HRESULT WINAPI Meter_GetChannelsPeakValues(IAudioMeterInformation *iface, UINT32 count, float *peaks)
{
    if (!peaks)
        return E_POINTER;
    if (count != AE_CHANNELS)
        return E_INVALIDARG;
    return get_peaks(iface, peaks);
}

static HRESULT WINAPI Meter_QueryHardwareSupport(IAudioMeterInformation *iface, DWORD *mask)
{
    if (!mask)
        return E_POINTER;
    *mask = 0;
    return S_OK;
}

static const IAudioMeterInformationVtbl AudioMeter_Vtbl =
{
    Meter_QueryInterface,
    Meter_AddRef,
    Meter_Release,
    Meter_GetPeakValue,
    Meter_GetMeteringChannelCount,
    Meter_GetChannelsPeakValues,
    Meter_QueryHardwareSupport
};

HRESULT AudioMeter_Create(const GUID *device, EDataFlow flow, IAudioMeterInformation **out)
{
    AE_SESSION_INFO key;
    SessionWrapper *This;

    memset(&key, 0, sizeof(key));
    key.Flow = flow == eCapture ? AE_FLOW_CAPTURE : AE_FLOW_RENDER;
    key.Guid = *device;
    This = session_wrapper_create(&key);
    if (!This)
        return E_OUTOFMEMORY;
    This->device = TRUE;
    *out = &This->IAudioMeterInformation_iface;
    return S_OK;
}

static HRESULT WINAPI SimpleVolume_SetMasterVolume(ISimpleAudioVolume *iface, float level, const GUID *context)
{
    AE_SESSION_INFO info;

    if (!valid_volume(level))
        return E_INVALIDARG;
    memset(&info, 0, sizeof(info));
    info.Volume = level;
    return session_request(SessionWrapper_from_ISimpleAudioVolume(iface), AE_FIELD_VOLUME, &info);
}

static HRESULT WINAPI SimpleVolume_GetMasterVolume(ISimpleAudioVolume *iface, float *level)
{
    AE_SESSION_INFO info;
    HRESULT hr;

    if (!level)
        return NULL_PTR_ERR;
    hr = session_request(SessionWrapper_from_ISimpleAudioVolume(iface), 0, &info);
    if (SUCCEEDED(hr))
        *level = info.Volume;
    return hr;
}

static HRESULT WINAPI SimpleVolume_SetMute(ISimpleAudioVolume *iface, BOOL mute, const GUID *context)
{
    AE_SESSION_INFO info;

    memset(&info, 0, sizeof(info));
    info.Mute = mute != FALSE;
    return session_request(SessionWrapper_from_ISimpleAudioVolume(iface), AE_FIELD_MUTE, &info);
}

static HRESULT WINAPI SimpleVolume_GetMute(ISimpleAudioVolume *iface, BOOL *mute)
{
    AE_SESSION_INFO info;
    HRESULT hr;

    if (!mute)
        return NULL_PTR_ERR;
    hr = session_request(SessionWrapper_from_ISimpleAudioVolume(iface), 0, &info);
    if (SUCCEEDED(hr))
        *mute = info.Mute;
    return hr;
}

static const ISimpleAudioVolumeVtbl SimpleAudioVolume_Vtbl =
{
    SimpleVolume_QueryInterface,
    SimpleVolume_AddRef,
    SimpleVolume_Release,
    SimpleVolume_SetMasterVolume,
    SimpleVolume_GetMasterVolume,
    SimpleVolume_SetMute,
    SimpleVolume_GetMute
};

static HRESULT WINAPI ChannelVolume_GetChannelCount(IChannelAudioVolume *iface, UINT32 *out)
{
    if (!out)
        return NULL_PTR_ERR;
    *out = AE_CHANNELS;
    return S_OK;
}

static HRESULT WINAPI ChannelVolume_SetChannelVolume(IChannelAudioVolume *iface, UINT32 index, float level, const GUID *context)
{
    SessionWrapper *This = SessionWrapper_from_IChannelAudioVolume(iface);
    AE_SESSION_INFO info;
    HRESULT hr;

    if (!valid_volume(level) || index >= AE_CHANNELS)
        return E_INVALIDARG;
    hr = session_request(This, 0, &info);
    if (FAILED(hr))
        return hr;
    info.Channels[index] = level;
    return session_request(This, AE_FIELD_CHANNELS, &info);
}

static HRESULT WINAPI ChannelVolume_GetChannelVolume(IChannelAudioVolume *iface, UINT32 index, float *level)
{
    AE_SESSION_INFO info;
    HRESULT hr;

    if (!level)
        return NULL_PTR_ERR;
    if (index >= AE_CHANNELS)
        return E_INVALIDARG;
    hr = session_request(SessionWrapper_from_IChannelAudioVolume(iface), 0, &info);
    if (SUCCEEDED(hr))
        *level = info.Channels[index];
    return hr;
}

static HRESULT WINAPI ChannelVolume_SetAllVolumes(IChannelAudioVolume *iface, UINT32 count, const float *levels, const GUID *context)
{
    AE_SESSION_INFO info;
    UINT32 i;

    if (!levels)
        return NULL_PTR_ERR;
    if (count != AE_CHANNELS)
        return E_INVALIDARG;
    memset(&info, 0, sizeof(info));
    for (i = 0; i < count; ++i)
    {
        if (!valid_volume(levels[i]))
            return E_INVALIDARG;
        info.Channels[i] = levels[i];
    }
    return session_request(SessionWrapper_from_IChannelAudioVolume(iface), AE_FIELD_CHANNELS, &info);
}

static HRESULT WINAPI ChannelVolume_GetAllVolumes(IChannelAudioVolume *iface, UINT32 count, float *levels)
{
    AE_SESSION_INFO info;
    HRESULT hr;

    if (!levels)
        return NULL_PTR_ERR;
    if (count != AE_CHANNELS)
        return E_INVALIDARG;
    hr = session_request(SessionWrapper_from_IChannelAudioVolume(iface), 0, &info);
    if (SUCCEEDED(hr))
        memcpy(levels, info.Channels, sizeof(info.Channels));
    return hr;
}

static const IChannelAudioVolumeVtbl ChannelAudioVolume_Vtbl =
{
    ChannelVolume_QueryInterface,
    ChannelVolume_AddRef,
    ChannelVolume_Release,
    ChannelVolume_GetChannelCount,
    ChannelVolume_SetChannelVolume,
    ChannelVolume_GetChannelVolume,
    ChannelVolume_SetAllVolumes,
    ChannelVolume_GetAllVolumes
};

static HRESULT WINAPI SessionEnum_QueryInterface(IAudioSessionEnumerator *iface, REFIID riid, void **ppv)
{
    if (!ppv)
        return E_POINTER;
    *ppv = NULL;
    if (!IsEqualIID(riid, &IID_IUnknown) && !IsEqualIID(riid, &IID_IAudioSessionEnumerator))
        return E_NOINTERFACE;
    *ppv = iface;
    IAudioSessionEnumerator_AddRef(iface);
    return S_OK;
}

static ULONG WINAPI SessionEnum_AddRef(IAudioSessionEnumerator *iface)
{
    return InterlockedIncrement(&SessionEnumerator_from_IAudioSessionEnumerator(iface)->ref);
}

static ULONG WINAPI SessionEnum_Release(IAudioSessionEnumerator *iface)
{
    SessionEnumerator *This = SessionEnumerator_from_IAudioSessionEnumerator(iface);
    ULONG ref = InterlockedDecrement(&This->ref);

    if (!ref)
        HeapFree(GetProcessHeap(), 0, This);
    return ref;
}

static HRESULT WINAPI SessionEnum_GetCount(IAudioSessionEnumerator *iface, INT *count)
{
    if (!count)
        return E_POINTER;
    *count = SessionEnumerator_from_IAudioSessionEnumerator(iface)->count;
    return S_OK;
}

static HRESULT WINAPI SessionEnum_GetSession(IAudioSessionEnumerator *iface, INT index, IAudioSessionControl **out)
{
    SessionEnumerator *This = SessionEnumerator_from_IAudioSessionEnumerator(iface);
    SessionWrapper *wrapper;

    if (!out)
        return E_POINTER;
    *out = NULL;
    if (index < 0 || index >= This->count)
        return E_INVALIDARG;
    wrapper = session_wrapper_create(&This->keys[index]);
    if (!wrapper)
        return E_OUTOFMEMORY;
    *out = (IAudioSessionControl *)&wrapper->IAudioSessionControl2_iface;
    return S_OK;
}

static const IAudioSessionEnumeratorVtbl SessionEnumerator_Vtbl =
{
    SessionEnum_QueryInterface,
    SessionEnum_AddRef,
    SessionEnum_Release,
    SessionEnum_GetCount,
    SessionEnum_GetSession
};

static HRESULT WINAPI SessionManager_QueryInterface(IAudioSessionManager2 *iface, REFIID riid, void **ppv)
{
    if (!ppv)
        return E_POINTER;
    *ppv = NULL;
    if (!IsEqualIID(riid, &IID_IUnknown) && !IsEqualIID(riid, &IID_IAudioSessionManager) &&
        !IsEqualIID(riid, &IID_IAudioSessionManager2))
        return E_NOINTERFACE;
    *ppv = iface;
    IAudioSessionManager2_AddRef(iface);
    return S_OK;
}

static ULONG WINAPI SessionManager_AddRef(IAudioSessionManager2 *iface)
{
    return InterlockedIncrement(&SessionManager_from_IAudioSessionManager2(iface)->ref);
}

static ULONG WINAPI SessionManager_Release(IAudioSessionManager2 *iface)
{
    SessionManager *This = SessionManager_from_IAudioSessionManager2(iface);
    ULONG ref = InterlockedDecrement(&This->ref);

    if (!ref)
    {
        IMMDevice_Release(This->device);
        HeapFree(GetProcessHeap(), 0, This);
    }
    return ref;
}

static HRESULT get_own_session(IAudioSessionManager2 *iface, const GUID *guid, REFIID riid, void **out)
{
    SessionManager *This = SessionManager_from_IAudioSessionManager2(iface);
    SessionWrapper *wrapper;
    AE_SESSION_INFO key, info;
    HRESULT hr;

    if (!out)
        return E_POINTER;
    *out = NULL;

    key.Guid = guid ? *guid : GUID_NULL;
    key.Pid = GetCurrentProcessId();
    key.Flow = This->flow;
    wrapper = session_wrapper_create(&key);
    if (!wrapper)
        return E_OUTOFMEMORY;
    hr = session_request(wrapper, 0, &info);        /* Makes it exist */
    if (SUCCEEDED(hr))
        hr = SessionControl_QueryInterface(&wrapper->IAudioSessionControl2_iface, riid, out);
    SessionControl_Release(&wrapper->IAudioSessionControl2_iface);
    return hr;
}

static HRESULT WINAPI SessionManager_GetAudioSessionControl(IAudioSessionManager2 *iface, const GUID *guid,
        DWORD flags, IAudioSessionControl **out)
{
    return get_own_session(iface, guid, &IID_IAudioSessionControl, (void **)out);
}

static HRESULT WINAPI SessionManager_GetSimpleAudioVolume(IAudioSessionManager2 *iface, const GUID *guid,
        DWORD flags, ISimpleAudioVolume **out)
{
    return get_own_session(iface, guid, &IID_ISimpleAudioVolume, (void **)out);
}

static HRESULT WINAPI SessionManager_GetSessionEnumerator(IAudioSessionManager2 *iface, IAudioSessionEnumerator **out)
{
    SessionManager *This = SessionManager_from_IAudioSessionManager2(iface);
    SessionEnumerator *ret, *grown;
    AE_REQUEST request;
    AE_REPLY reply;
    UINT room = 16;
    HRESULT hr;

    if (!out)
        return E_POINTER;
    *out = NULL;

    ret = HeapAlloc(GetProcessHeap(), 0, FIELD_OFFSET(SessionEnumerator, keys[room]));
    if (!ret)
        return E_OUTOFMEMORY;
    ret->IAudioSessionEnumerator_iface.lpVtbl = &SessionEnumerator_Vtbl;
    ret->ref = 1;
    ret->count = 0;

    for (;;)
    {
        memset(&request, 0, sizeof(request));
        request.Op = AeEnumSession;
        request.Index = ret->count;
        request.Session.Flow = This->flow;
        hr = control_request(&request, &reply);
        if (hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND))
            break;
        if (SUCCEEDED(hr) && ret->count == room)
        {
            room *= 2;
            grown = HeapReAlloc(GetProcessHeap(), 0, ret, FIELD_OFFSET(SessionEnumerator, keys[room]));
            if (grown)
                ret = grown;
            else
                hr = E_OUTOFMEMORY;
        }
        if (FAILED(hr))
        {
            HeapFree(GetProcessHeap(), 0, ret);
            return hr;
        }
        ret->keys[ret->count++] = reply.Session;
    }

    *out = &ret->IAudioSessionEnumerator_iface;
    return S_OK;
}

static HRESULT WINAPI SessionManager_RegisterSessionNotification(IAudioSessionManager2 *iface, IAudioSessionNotification *notification)
{
    FIXME("(%p)->(%p) - stub\n", iface, notification);
    return S_OK;
}

static HRESULT WINAPI SessionManager_UnregisterSessionNotification(IAudioSessionManager2 *iface, IAudioSessionNotification *notification)
{
    FIXME("(%p)->(%p) - stub\n", iface, notification);
    return S_OK;
}

static HRESULT WINAPI SessionManager_RegisterDuckNotification(IAudioSessionManager2 *iface, const WCHAR *id, IAudioVolumeDuckNotification *notification)
{
    FIXME("(%p)->(%p) - stub\n", iface, notification);
    return S_OK;
}

static HRESULT WINAPI SessionManager_UnregisterDuckNotification(IAudioSessionManager2 *iface, IAudioVolumeDuckNotification *notification)
{
    FIXME("(%p)->(%p) - stub\n", iface, notification);
    return S_OK;
}

static const IAudioSessionManager2Vtbl SessionManager2_Vtbl =
{
    SessionManager_QueryInterface,
    SessionManager_AddRef,
    SessionManager_Release,
    SessionManager_GetAudioSessionControl,
    SessionManager_GetSimpleAudioVolume,
    SessionManager_GetSessionEnumerator,
    SessionManager_RegisterSessionNotification,
    SessionManager_UnregisterSessionNotification,
    SessionManager_RegisterDuckNotification,
    SessionManager_UnregisterDuckNotification
};

/* WHAT THE REST OF MMDEVAPI CALLS ********************************************/

static int WINAPI AUDDRV_GetPriority(void)
{
    return Priority_Preferred;
}

static void free_endpoints(WCHAR ***ids, GUID **guids, UINT *num)
{
    while (*num)
        HeapFree(GetProcessHeap(), 0, (*ids)[--*num]);
    HeapFree(GetProcessHeap(), 0, *ids);
    HeapFree(GetProcessHeap(), 0, *guids);
    *ids = NULL;
    *guids = NULL;
}

static HRESULT add_endpoint(WCHAR ***ids, GUID **guids, UINT *num, const WCHAR *name, const GUID *guid)
{
    SIZE_T size = (lstrlenW(name) + 1) * sizeof(WCHAR);
    WCHAR *copy = HeapAlloc(GetProcessHeap(), 0, size);

    if (!copy || *num == MAX_ENDPOINTS)
    {
        HeapFree(GetProcessHeap(), 0, copy);
        return E_OUTOFMEMORY;
    }
    memcpy(copy, name, size);
    (*ids)[*num] = copy;
    (*guids)[(*num)++] = *guid;
    return S_OK;
}

/* The real device first, then the made-up ones */
static HRESULT WINAPI AUDDRV_GetEndpointIDs(EDataFlow flow, WCHAR ***ids, GUID **guids, UINT *num, UINT *def_index)
{
    const ULONG kind = flow == eCapture ? AE_DEVICE_RECORDS : AE_DEVICE_PLAYS;
    const ULONG def = flow == eCapture ? AE_DEVICE_DEFAULT_RECORD : AE_DEVICE_DEFAULT_PLAY;
    AE_REQUEST request;
    AE_REPLY reply;
    HANDLE pipe;
    HRESULT hr;
    ULONG index;

    TRACE("%d %p %p %p %p\n", flow, ids, guids, num, def_index);

    *num = 0;
    *def_index = 0;
    *ids = HeapAlloc(GetProcessHeap(), 0, MAX_ENDPOINTS * sizeof(WCHAR *));
    *guids = HeapAlloc(GetProcessHeap(), 0, MAX_ENDPOINTS * sizeof(GUID));
    if (!*ids || !*guids)
    {
        free_endpoints(ids, guids, num);
        return E_OUTOFMEMORY;
    }

    hr = engine_connect(flow, &pipe, &reply);
    if (pipe == INVALID_HANDLE_VALUE)
    {
        WARN("No audio engine for flow %d: %08x\n", flow, hr);
        return S_OK;
    }
    if (SUCCEEDED(hr))
    {
        reply.Session.Name[AE_NAME_LENGTH - 1] = 0;
        hr = add_endpoint(ids, guids, num, reply.Session.Name, flow == eCapture ? &capture_guid : &render_guid);
    }
    else
    {
        WARN("No device for flow %d: %08x\n", flow, hr);
        hr = S_OK;
    }

    for (index = 0; SUCCEEDED(hr); ++index)
    {
        memset(&request, 0, sizeof(request));
        request.Op = AeEnumDevice;
        request.Index = index;
        if (FAILED(engine_request(pipe, &request, &reply)))
            break;
        if (reply.Device.Kind & AE_DEVICE_REAL || !(reply.Device.Kind & kind))
            continue;
        if (reply.Device.Kind & def)
            *def_index = *num;
        reply.Device.Name[AE_NAME_LENGTH - 1] = 0;
        hr = add_endpoint(ids, guids, num, reply.Device.Name, &reply.Device.Id);
    }
    CloseHandle(pipe);
    if (FAILED(hr))
        free_endpoints(ids, guids, num);
    return hr;
}

static ULONG64 WINAPI AUDDRV_GetGeneration(void)
{
    AE_REQUEST request;
    AE_REPLY reply;

    memset(&request, 0, sizeof(request));
    request.Op = AeEnumDevice;
    return SUCCEEDED(control_request(&request, &reply)) ? reply.Section : 0;
}

static HRESULT WINAPI AUDDRV_GetAudioEndpoint(void *key, IMMDevice *dev, IAudioClient **out)
{
    const GUID *guid = key;
    AE_REPLY reply;
    ACImpl *This;
    EDataFlow flow;
    HANDLE pipe;
    BOOL real;
    HRESULT hr;

    TRACE("%s %p %p\n", debugstr_guid(guid), dev, out);

    *out = NULL;
    flow = CONTAINING_RECORD(dev, MMDevice, IMMDevice_iface)->flow;
    real = IsEqualGUID(guid, flow == eCapture ? &capture_guid : &render_guid);

    hr = engine_connect(flow, &pipe, &reply);
    if (pipe != INVALID_HANDLE_VALUE && (SUCCEEDED(hr) || !real))
    {
        AE_REQUEST request;
        AE_REPLY answer;

        /* A made-up device is there without a sound card, too */
        memset(&request, 0, sizeof(request));
        request.Op = AeUseDevice;
        request.Device.Id = *guid;
        hr = engine_request(pipe, &request, &answer);
    }
    if (FAILED(hr))
    {
        if (pipe != INVALID_HANDLE_VALUE)
        {
            CloseHandle(pipe);
            hr = AUDCLNT_E_DEVICE_INVALIDATED;
        }
        return hr;
    }

    This = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*This));
    if (!This)
    {
        CloseHandle(pipe);
        return E_OUTOFMEMORY;
    }

    hr = CoCreateFreeThreadedMarshaler((IUnknown *)&This->IAudioClient_iface, &This->marshal);
    if (FAILED(hr))
    {
        CloseHandle(pipe);
        HeapFree(GetProcessHeap(), 0, This);
        return hr;
    }

    This->IAudioClient_iface.lpVtbl = &AudioClient_Vtbl;
    This->IAudioRenderClient_iface.lpVtbl = &RenderClient_Vtbl;
    This->IAudioCaptureClient_iface.lpVtbl = &CaptureClient_Vtbl;
    This->IAudioClock_iface.lpVtbl = &AudioClock_Vtbl;
    This->IAudioClock2_iface.lpVtbl = &AudioClock2_Vtbl;
    This->IAudioStreamVolume_iface.lpVtbl = &StreamVolume_Vtbl;
    This->ref = 1;
    This->pipe = pipe;
    This->flow = flow;
    This->engine_rate = reply.Rate;
    This->engine_period = reply.PeriodFrames;
    This->surround = reply.Surround && real;
    InitializeCriticalSection(&This->lock);
    This->parent = dev;
    IMMDevice_AddRef(dev);

    *out = &This->IAudioClient_iface;
    return S_OK;
}

static HRESULT WINAPI AUDDRV_GetAudioSessionManager(IMMDevice *device, IAudioSessionManager2 **out)
{
    SessionManager *This;

    This = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*This));
    if (!This)
        return E_OUTOFMEMORY;

    This->IAudioSessionManager2_iface.lpVtbl = &SessionManager2_Vtbl;
    This->ref = 1;
    This->device = device;
    IMMDevice_AddRef(device);
    This->flow = CONTAINING_RECORD(device, MMDevice, IMMDevice_iface)->flow == eCapture ?
                 AE_FLOW_CAPTURE : AE_FLOW_RENDER;

    *out = &This->IAudioSessionManager2_iface;
    return S_OK;
}

void init_engine_driver(HINSTANCE instance)
{
    drvs.module = instance;
    lstrcpyW(drvs.module_name, L"audiosrv.exe");
    drvs.priority = AUDDRV_GetPriority();
    drvs.pGetPriority = AUDDRV_GetPriority;
    drvs.pGetEndpointIDs = AUDDRV_GetEndpointIDs;
    drvs.pGetGeneration = AUDDRV_GetGeneration;
    drvs.pGetAudioEndpoint = AUDDRV_GetAudioEndpoint;
    drvs.pGetAudioSessionManager = AUDDRV_GetAudioSessionManager;
}
