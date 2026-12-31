/*
 * PROJECT:     PawOS media parts
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     msauddecmft.dll: AAC sound for every program that asks Media Foundation (Firefox, Chrome, ...)
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * A Media Foundation transform around FFmpeg's AAC decoder. It takes AAC packets, bare (as MP4 files hold them) or with
 * ADTS headers, and gives back float or 16-bit samples. The interface follows Microsoft's public description of
 * its "AAC Decoder" and "Basic MFT Processing Model" pages.
 */

#define INITGUID
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mferror.h>
#include <mftransform.h>
#include <new>
#include <vector>
extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
/* Asking for this one decoder by name keeps all the others out of the DLL */
extern const AVCodec ff_aac_decoder;
}

/* The numbers under which programs know the AAC decoder and Media Foundation's formats */
DEFINE_GUID(CLSID_PawAacDecoder, 0x32d186a7, 0x218f, 0x4c75, 0x88, 0x76, 0xdd, 0x77, 0x27, 0x3a, 0x89, 0x99);
DEFINE_GUID(Sub_AAC, 0x00001610, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71);
DEFINE_GUID(Sub_RawAAC, 0x000000ff, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71);
DEFINE_GUID(Sub_Float, 0x00000003, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71);
DEFINE_GUID(Sub_PCM, 0x00000001, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71);

#define PAYLOAD_RAW     0
#define PAYLOAD_ADTS    1
#define INFO_SIZE       12      /* the part of HEAACWAVEINFO after the WAVEFORMATEX, before the AudioSpecificConfig */
#define MAX_FRAMES      4096    /* samples per channel in the longest packet */
#define MAX_CHANNELS    8
#define MAX_PENDING     (1024 * 1024)

static LONG g_objects;

struct CLock
{
    CRITICAL_SECTION &Section;
    CLock(CRITICAL_SECTION &section) : Section(section) { EnterCriticalSection(&Section); }
    ~CLock() { LeaveCriticalSection(&Section); }
};

class CAacDecoder final : public IMFTransform
{
    LONG Refs;
    CRITICAL_SECTION Section;
    IMFAttributes *Attributes;
    IMFMediaType *InputType, *OutputType;
    UINT32 Rate, Channels, Mask, Payload;
    BOOL IsFloat;
    BOOL TypeChanged;           /* the sound differs from the agreed format: the program must pick again */
    AVCodecContext *Codec;
    AVPacket *Packet;
    AVFrame *Frame;
    BOOL HaveFrame;
    std::vector<BYTE> Config;
    std::vector<BYTE> Pending;  /* ADTS bytes that are not decoded yet */
    IMFSample *Input;           /* bare packet that is not decoded yet */
    BOOL Draining;
    LONGLONG Time;              /* of the next picture of sound, -1: unknown */

    ~CAacDecoder()
    {
        CloseCodec();
        av_packet_free(&Packet);
        av_frame_free(&Frame);
        if (Input) Input->Release();
        if (InputType) InputType->Release();
        if (OutputType) OutputType->Release();
        if (Attributes) Attributes->Release();
        DeleteCriticalSection(&Section);
        InterlockedDecrement(&g_objects);
    }

    void CloseCodec()
    {
        avcodec_free_context(&Codec);
        HaveFrame = FALSE;
    }

    HRESULT OpenCodec()
    {
        CloseCodec();
        Codec = avcodec_alloc_context3(&ff_aac_decoder);
        if (!Codec)
            return E_OUTOFMEMORY;
        Codec->sample_rate = Rate;
        av_channel_layout_default(&Codec->ch_layout, Channels);
        if (!Config.empty())
        {
            Codec->extradata = (uint8_t *)av_mallocz(Config.size() + AV_INPUT_BUFFER_PADDING_SIZE);
            if (!Codec->extradata)
                return E_OUTOFMEMORY;
            memcpy(Codec->extradata, Config.data(), Config.size());
            Codec->extradata_size = (int)Config.size();
        }
        if (avcodec_open2(Codec, &ff_aac_decoder, NULL) < 0)
        {
            CloseCodec();
            return MF_E_INVALIDMEDIATYPE;
        }
        /* The description inside the stream wins over the one from the program */
        if (Codec->sample_rate > 0)
            Rate = Codec->sample_rate;
        if (Codec->ch_layout.nb_channels > 0)
            SetLayout(&Codec->ch_layout);
        return S_OK;
    }

    void SetLayout(const AVChannelLayout *layout)
    {
        Channels = layout->nb_channels;
        /* FFmpeg's first 18 speaker bits are the ones Windows uses */
        Mask = layout->order == AV_CHANNEL_ORDER_NATIVE && !(layout->u.mask >> 18) ? (UINT32)layout->u.mask : 0;
    }

    static BOOL IsAac(const GUID &sub)
    {
        return IsEqualGUID(sub, Sub_AAC) || IsEqualGUID(sub, Sub_RawAAC);
    }

    HRESULT MakeOutputType(BOOL isFloat, IMFMediaType **result)
    {
        IMFMediaType *type;
        UINT32 bytes = isFloat ? 4 : 2;
        HRESULT hr = MFCreateMediaType(&type);
        if (FAILED(hr))
            return hr;
        if (FAILED(hr = type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio)) ||
            FAILED(hr = type->SetGUID(MF_MT_SUBTYPE, isFloat ? Sub_Float : Sub_PCM)) ||
            FAILED(hr = type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, bytes * 8)) ||
            FAILED(hr = type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, Rate)) ||
            FAILED(hr = type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, Channels)) ||
            FAILED(hr = type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, bytes * Channels)) ||
            FAILED(hr = type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, bytes * Channels * Rate)) ||
            FAILED(hr = type->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE)) ||
            FAILED(hr = type->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, TRUE)) ||
            (Mask && FAILED(hr = type->SetUINT32(MF_MT_AUDIO_CHANNEL_MASK, Mask))))
        {
            type->Release();
            return hr;
        }
        *result = type;
        return S_OK;
    }

    /* Takes the next whole ADTS packet out of the waiting bytes */
    BOOL NextAdts(size_t *start, size_t *size)
    {
        size_t at = 0;
        while (at + 7 <= Pending.size())
        {
            const BYTE *p = &Pending[at];
            size_t length = ((p[3] & 3) << 11) | (p[4] << 3) | (p[5] >> 5);
            if (p[0] == 0xff && (p[1] & 0xf6) == 0xf0 && length >= 7)
            {
                if (at + length > Pending.size())
                    break;
                *start = at;
                *size = length;
                return TRUE;
            }
            at++;
        }
        if (at)
            Pending.erase(Pending.begin(), Pending.begin() + at);
        return FALSE;
    }

    HRESULT FillPacket(const BYTE *data, size_t size)
    {
        av_packet_unref(Packet);
        if (av_new_packet(Packet, (int)size) < 0)
            return E_OUTOFMEMORY;
        memcpy(Packet->data, data, size);
        return S_OK;
    }

    /* Decodes until there is sound or nothing left to decode */
    HRESULT Decode()
    {
        while (!HaveFrame)
        {
            HRESULT hr;
            if (Payload == PAYLOAD_ADTS)
            {
                size_t start, size;
                if (!NextAdts(&start, &size))
                    return MF_E_TRANSFORM_NEED_MORE_INPUT;
                hr = FillPacket(&Pending[start], size);
                Pending.erase(Pending.begin(), Pending.begin() + start + size);
            }
            else
            {
                IMFMediaBuffer *buffer = NULL;
                BYTE *data;
                DWORD size;
                if (!Input)
                    return MF_E_TRANSFORM_NEED_MORE_INPUT;
                if (SUCCEEDED(Input->GetSampleTime(&Time)) == FALSE)
                    Time = -1;
                hr = Input->ConvertToContiguousBuffer(&buffer);
                if (SUCCEEDED(hr) && SUCCEEDED(hr = buffer->Lock(&data, NULL, &size)))
                {
                    hr = FillPacket(data, size);
                    buffer->Unlock();
                }
                if (buffer)
                    buffer->Release();
                Input->Release();
                Input = NULL;
            }
            if (FAILED(hr))
                return hr;

            /* A damaged packet is skipped, the next ones are usually fine */
            if (avcodec_send_packet(Codec, Packet) >= 0 && avcodec_receive_frame(Codec, Frame) >= 0)
                HaveFrame = Frame->nb_samples > 0 && Frame->nb_samples <= MAX_FRAMES &&
                            Frame->ch_layout.nb_channels > 0 && Frame->ch_layout.nb_channels <= MAX_CHANNELS &&
                            Frame->format == AV_SAMPLE_FMT_FLTP;
            av_packet_unref(Packet);
        }
        return S_OK;
    }

    void CopySound(BYTE *out)
    {
        INT count = Frame->nb_samples, channels = Frame->ch_layout.nb_channels;
        for (INT c = 0; c < channels; c++)
        {
            const float *in = (const float *)Frame->extended_data[c];
            if (IsFloat)
            {
                float *to = (float *)out + c;
                for (INT i = 0; i < count; i++, to += channels)
                    *to = in[i];
            }
            else
            {
                SHORT *to = (SHORT *)out + c;
                for (INT i = 0; i < count; i++, to += channels)
                {
                    float value = in[i] * 32768.0f;
                    *to = value >= 32767.0f ? 32767 : value <= -32768.0f ? -32768 : (SHORT)lrintf(value);
                }
            }
        }
    }

    void DropData()
    {
        if (Input)
            Input->Release();
        Input = NULL;
        Pending.clear();
        HaveFrame = FALSE;
        Draining = FALSE;
        Time = -1;
        if (Codec)
            avcodec_flush_buffers(Codec);
    }

public:
    CAacDecoder() : Refs(1), Attributes(NULL), InputType(NULL), OutputType(NULL), Rate(48000), Channels(2), Mask(3), Payload(0),
        IsFloat(TRUE), TypeChanged(FALSE), Codec(NULL), Packet(av_packet_alloc()), Frame(av_frame_alloc()), HaveFrame(FALSE),
        Input(NULL), Draining(FALSE), Time(-1)
    {
        InitializeCriticalSection(&Section);
        InterlockedIncrement(&g_objects);
    }

    HRESULT Begin()
    {
        return Packet && Frame ? MFCreateAttributes(&Attributes, 4) : E_OUTOFMEMORY;
    }

    STDMETHODIMP QueryInterface(REFIID iid, void **out)
    {
        if (!out)
            return E_POINTER;
        if (IsEqualIID(iid, IID_IUnknown) || IsEqualIID(iid, IID_IMFTransform))
        {
            *out = static_cast<IMFTransform *>(this);
            AddRef();
            return S_OK;
        }
        *out = NULL;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&Refs); }
    STDMETHODIMP_(ULONG) Release()
    {
        LONG refs = InterlockedDecrement(&Refs);
        if (!refs)
            delete this;
        return refs;
    }

    STDMETHODIMP GetStreamLimits(DWORD *inMin, DWORD *inMax, DWORD *outMin, DWORD *outMax)
    {
        if (!inMin || !inMax || !outMin || !outMax)
            return E_POINTER;
        *inMin = *inMax = *outMin = *outMax = 1;
        return S_OK;
    }
    STDMETHODIMP GetStreamCount(DWORD *in, DWORD *out)
    {
        if (!in || !out)
            return E_POINTER;
        *in = *out = 1;
        return S_OK;
    }
    /* Both streams have the number 0, which is what this answer means */
    STDMETHODIMP GetStreamIDs(DWORD, DWORD *, DWORD, DWORD *) { return E_NOTIMPL; }

    STDMETHODIMP GetInputStreamInfo(DWORD id, MFT_INPUT_STREAM_INFO *info)
    {
        if (!info)
            return E_POINTER;
        if (id)
            return MF_E_INVALIDSTREAMNUMBER;
        ZeroMemory(info, sizeof(*info));
        info->dwFlags = MFT_INPUT_STREAM_WHOLE_SAMPLES | MFT_INPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER;
        return S_OK;
    }

    STDMETHODIMP GetOutputStreamInfo(DWORD id, MFT_OUTPUT_STREAM_INFO *info)
    {
        if (!info)
            return E_POINTER;
        if (id)
            return MF_E_INVALIDSTREAMNUMBER;
        CLock lock(Section);
        ZeroMemory(info, sizeof(*info));
        info->dwFlags = MFT_OUTPUT_STREAM_WHOLE_SAMPLES | MFT_OUTPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER;
        info->cbSize = MAX_FRAMES * Channels * (IsFloat ? 4 : 2);
        return S_OK;
    }

    STDMETHODIMP GetAttributes(IMFAttributes **out)
    {
        if (!out)
            return E_POINTER;
        *out = Attributes;
        Attributes->AddRef();
        return S_OK;
    }
    STDMETHODIMP GetInputStreamAttributes(DWORD, IMFAttributes **) { return E_NOTIMPL; }
    STDMETHODIMP GetOutputStreamAttributes(DWORD, IMFAttributes **) { return E_NOTIMPL; }
    STDMETHODIMP DeleteInputStream(DWORD) { return E_NOTIMPL; }
    STDMETHODIMP AddInputStreams(DWORD, DWORD *) { return E_NOTIMPL; }

    STDMETHODIMP GetInputAvailableType(DWORD id, DWORD index, IMFMediaType **out)
    {
        IMFMediaType *type;
        if (!out)
            return E_POINTER;
        if (id)
            return MF_E_INVALIDSTREAMNUMBER;
        if (index > 1)
            return MF_E_NO_MORE_TYPES;
        HRESULT hr = MFCreateMediaType(&type);
        if (FAILED(hr))
            return hr;
        type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        type->SetGUID(MF_MT_SUBTYPE, Sub_AAC);
        type->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, index ? PAYLOAD_ADTS : PAYLOAD_RAW);
        *out = type;
        return S_OK;
    }

    STDMETHODIMP GetOutputAvailableType(DWORD id, DWORD index, IMFMediaType **out)
    {
        if (!out)
            return E_POINTER;
        if (id)
            return MF_E_INVALIDSTREAMNUMBER;
        CLock lock(Section);
        if (!InputType)
            return MF_E_TRANSFORM_TYPE_NOT_SET;
        return index > 1 ? MF_E_NO_MORE_TYPES : MakeOutputType(!index, out);
    }

    STDMETHODIMP SetInputType(DWORD id, IMFMediaType *type, DWORD flags)
    {
        GUID guid;
        UINT32 rate = 0, channels = 0, payload = PAYLOAD_RAW, size = 0;
        std::vector<BYTE> config;
        if (id)
            return MF_E_INVALIDSTREAMNUMBER;
        CLock lock(Section);
        if (Input || HaveFrame)
            return MF_E_TRANSFORM_CANNOT_CHANGE_MEDIATYPE_WHILE_PROCESSING;
        if (!type)
        {
            if (flags & MFT_SET_TYPE_TEST_ONLY)
                return S_OK;
            CloseCodec();
            if (InputType) InputType->Release();
            if (OutputType) OutputType->Release();
            InputType = OutputType = NULL;
            return S_OK;
        }
        if (FAILED(type->GetGUID(MF_MT_MAJOR_TYPE, &guid)) || !IsEqualGUID(guid, MFMediaType_Audio) ||
            FAILED(type->GetGUID(MF_MT_SUBTYPE, &guid)) || !IsAac(guid))
            return MF_E_INVALIDMEDIATYPE;
        type->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
        type->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels);
        type->GetUINT32(MF_MT_AAC_PAYLOAD_TYPE, &payload);
        if (rate < 7350 || rate > 96000 || !channels || channels > MAX_CHANNELS || payload > PAYLOAD_ADTS)
            return MF_E_INVALIDMEDIATYPE;
        if (SUCCEEDED(type->GetBlobSize(MF_MT_USER_DATA, &size)) && size && size < 65536)
        {
            size_t skip = IsEqualGUID(guid, Sub_AAC) ? INFO_SIZE : 0;
            config.resize(size);
            if (FAILED(type->GetBlob(MF_MT_USER_DATA, config.data(), size, NULL)))
                return MF_E_INVALIDMEDIATYPE;
            config.erase(config.begin(), config.begin() + (skip < size ? skip : size));
        }
        if (payload == PAYLOAD_RAW && config.size() < 2)
            return MF_E_INVALIDMEDIATYPE;
        if (flags & MFT_SET_TYPE_TEST_ONLY)
            return S_OK;

        /* ADTS packets carry the description themselves */
        if (payload == PAYLOAD_ADTS)
            config.clear();
        Rate = rate;
        Channels = channels;
        Mask = channels == 1 ? 4 : channels == 2 ? 3 : channels == 6 ? 0x3f : 0;
        Payload = payload;
        Config.swap(config);
        Pending.clear();
        Draining = FALSE;
        Time = -1;
        HRESULT hr = OpenCodec();
        if (FAILED(hr))
            return hr;
        type->AddRef();
        if (InputType) InputType->Release();
        InputType = type;
        if (OutputType) OutputType->Release();
        OutputType = NULL;
        TypeChanged = FALSE;
        return S_OK;
    }

    STDMETHODIMP SetOutputType(DWORD id, IMFMediaType *type, DWORD flags)
    {
        GUID guid;
        UINT32 value;
        if (id)
            return MF_E_INVALIDSTREAMNUMBER;
        CLock lock(Section);
        if (!type)
        {
            if (!(flags & MFT_SET_TYPE_TEST_ONLY))
            {
                if (OutputType) OutputType->Release();
                OutputType = NULL;
            }
            return S_OK;
        }
        if (!InputType)
            return MF_E_TRANSFORM_TYPE_NOT_SET;
        if (FAILED(type->GetGUID(MF_MT_MAJOR_TYPE, &guid)) || !IsEqualGUID(guid, MFMediaType_Audio) ||
            FAILED(type->GetGUID(MF_MT_SUBTYPE, &guid)))
            return MF_E_INVALIDMEDIATYPE;
        BOOL isFloat = IsEqualGUID(guid, Sub_Float);
        if ((!isFloat && !IsEqualGUID(guid, Sub_PCM)) ||
            (SUCCEEDED(type->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &value)) && value != (isFloat ? 32u : 16u)) ||
            (SUCCEEDED(type->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &value)) && value != Rate) ||
            (SUCCEEDED(type->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &value)) && value != Channels))
            return MF_E_INVALIDMEDIATYPE;
        if (flags & MFT_SET_TYPE_TEST_ONLY)
            return S_OK;
        IMFMediaType *full;
        HRESULT hr = MakeOutputType(isFloat, &full);
        if (FAILED(hr))
            return hr;
        if (OutputType) OutputType->Release();
        OutputType = full;
        IsFloat = isFloat;
        TypeChanged = FALSE;
        return S_OK;
    }

    HRESULT CopyType(IMFMediaType *from, IMFMediaType **out)
    {
        IMFMediaType *type;
        if (!from)
            return MF_E_TRANSFORM_TYPE_NOT_SET;
        HRESULT hr = MFCreateMediaType(&type);
        if (SUCCEEDED(hr) && FAILED(hr = from->CopyAllItems(type)))
            type->Release();
        if (SUCCEEDED(hr))
            *out = type;
        return hr;
    }
    STDMETHODIMP GetInputCurrentType(DWORD id, IMFMediaType **out)
    {
        if (!out)
            return E_POINTER;
        CLock lock(Section);
        return id ? MF_E_INVALIDSTREAMNUMBER : CopyType(InputType, out);
    }
    STDMETHODIMP GetOutputCurrentType(DWORD id, IMFMediaType **out)
    {
        if (!out)
            return E_POINTER;
        CLock lock(Section);
        return id ? MF_E_INVALIDSTREAMNUMBER : CopyType(OutputType, out);
    }

    STDMETHODIMP GetInputStatus(DWORD id, DWORD *flags)
    {
        if (!flags)
            return E_POINTER;
        if (id)
            return MF_E_INVALIDSTREAMNUMBER;
        CLock lock(Section);
        *flags = Input || HaveFrame || Draining ? 0 : MFT_INPUT_STATUS_ACCEPT_DATA;
        return S_OK;
    }
    STDMETHODIMP GetOutputStatus(DWORD *) { return E_NOTIMPL; }
    STDMETHODIMP SetOutputBounds(LONGLONG, LONGLONG) { return E_NOTIMPL; }
    STDMETHODIMP ProcessEvent(DWORD, IMFMediaEvent *) { return E_NOTIMPL; }

    STDMETHODIMP ProcessMessage(MFT_MESSAGE_TYPE message, ULONG_PTR)
    {
        CLock lock(Section);
        switch (message)
        {
            case MFT_MESSAGE_COMMAND_FLUSH:
                DropData();
                break;
            case MFT_MESSAGE_COMMAND_DRAIN:
                Draining = TRUE;
                break;
            case MFT_MESSAGE_NOTIFY_START_OF_STREAM:
            case MFT_MESSAGE_NOTIFY_BEGIN_STREAMING:
                Draining = FALSE;
                break;
            case MFT_MESSAGE_SET_D3D_MANAGER:
                return E_NOTIMPL;
            default:
                break;
        }
        return S_OK;
    }

    STDMETHODIMP ProcessInput(DWORD id, IMFSample *sample, DWORD)
    {
        if (!sample)
            return E_POINTER;
        if (id)
            return MF_E_INVALIDSTREAMNUMBER;
        CLock lock(Section);
        if (!InputType || !OutputType || !Codec)
            return MF_E_TRANSFORM_TYPE_NOT_SET;
        if (Input || HaveFrame || Draining)
            return MF_E_NOTACCEPTING;
        if (Payload == PAYLOAD_RAW)
        {
            Input = sample;
            Input->AddRef();
            return S_OK;
        }

        size_t start, whole;
        if (NextAdts(&start, &whole))
            return MF_E_NOTACCEPTING;
        IMFMediaBuffer *buffer = NULL;
        LONGLONG time;
        BYTE *data;
        DWORD size;
        HRESULT hr = sample->ConvertToContiguousBuffer(&buffer);
        if (FAILED(hr))
            return hr;
        if (SUCCEEDED(hr = buffer->Lock(&data, NULL, &size)))
        {
            if (Pending.size() + size > MAX_PENDING)
                Pending.clear();
            /* With leftovers of the last sample the clock simply runs on */
            if (Pending.empty() || Time < 0)
                Time = SUCCEEDED(sample->GetSampleTime(&time)) ? time : Time;
            Pending.insert(Pending.end(), data, data + size);
            buffer->Unlock();
        }
        buffer->Release();
        return hr;
    }

    STDMETHODIMP ProcessOutput(DWORD flags, DWORD count, MFT_OUTPUT_DATA_BUFFER *out, DWORD *status)
    {
        IMFMediaBuffer *buffer = NULL;
        BYTE *data;
        DWORD room;
        if (!out || !status)
            return E_POINTER;
        if (count != 1 || flags)
            return E_INVALIDARG;
        *status = 0;
        CLock lock(Section);
        if (!InputType || !OutputType || !Codec)
            return MF_E_TRANSFORM_TYPE_NOT_SET;
        HRESULT hr = Decode();
        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT)
            Draining = FALSE;
        if (FAILED(hr))
            return hr;

        /* "HE" sound often turns out to have twice the rate or two channels only once it is decoded */
        if ((UINT32)Frame->sample_rate != Rate || (UINT32)Frame->ch_layout.nb_channels != Channels)
        {
            Rate = Frame->sample_rate;
            SetLayout(&Frame->ch_layout);
            TypeChanged = TRUE;
        }
        if (TypeChanged)
        {
            out->dwStatus = MFT_OUTPUT_DATA_BUFFER_FORMAT_CHANGE;
            return MF_E_TRANSFORM_STREAM_CHANGE;
        }
        if (!out->pSample)
            return E_INVALIDARG;

        DWORD need = Frame->nb_samples * Channels * (IsFloat ? 4 : 2);
        if (FAILED(hr = out->pSample->ConvertToContiguousBuffer(&buffer)))
            return hr;
        if (SUCCEEDED(hr = buffer->Lock(&data, &room, NULL)))
        {
            if (room < need)
                hr = MF_E_BUFFERTOOSMALL;
            else
                CopySound(data);
            buffer->Unlock();
        }
        if (SUCCEEDED(hr))
            hr = buffer->SetCurrentLength(need);
        buffer->Release();
        if (FAILED(hr))
            return hr;

        LONGLONG length = (LONGLONG)Frame->nb_samples * 10000000 / Rate;
        if (Time >= 0)
        {
            out->pSample->SetSampleTime(Time);
            Time += length;
        }
        out->pSample->SetSampleDuration(length);
        out->dwStatus = 0;
        HaveFrame = FALSE;
        av_frame_unref(Frame);
        return S_OK;
    }
};

struct CFactory : IClassFactory
{
    STDMETHODIMP QueryInterface(REFIID iid, void **out)
    {
        if (!out)
            return E_POINTER;
        *out = IsEqualIID(iid, IID_IUnknown) || IsEqualIID(iid, IID_IClassFactory) ? this : NULL;
        return *out ? S_OK : E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() { return 2; }
    STDMETHODIMP_(ULONG) Release() { return 1; }
    STDMETHODIMP CreateInstance(IUnknown *outer, REFIID iid, void **out)
    {
        if (!out)
            return E_POINTER;
        *out = NULL;
        if (outer)
            return CLASS_E_NOAGGREGATION;
        CAacDecoder *decoder = new (std::nothrow) CAacDecoder;
        if (!decoder)
            return E_OUTOFMEMORY;
        HRESULT hr = decoder->Begin();
        if (SUCCEEDED(hr))
            hr = decoder->QueryInterface(iid, out);
        decoder->Release();
        return hr;
    }
    STDMETHODIMP LockServer(BOOL lock)
    {
        lock ? InterlockedIncrement(&g_objects) : InterlockedDecrement(&g_objects);
        return S_OK;
    }
};

static CFactory g_factory;

extern "C" HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void **out)
{
    if (!out)
        return E_POINTER;
    *out = NULL;
    return IsEqualCLSID(clsid, CLSID_PawAacDecoder) ? g_factory.QueryInterface(iid, out) : CLASS_E_CLASSNOTAVAILABLE;
}

extern "C" HRESULT WINAPI DllCanUnloadNow(void)
{
    return g_objects ? S_FALSE : S_OK;
}

/* The registry entries come with the system (boot/bootdata/hivemedia.inf) */
extern "C" HRESULT WINAPI DllRegisterServer(void) { return S_OK; }
extern "C" HRESULT WINAPI DllUnregisterServer(void) { return S_OK; }
