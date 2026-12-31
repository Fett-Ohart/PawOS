/*
 * PROJECT:     Test this PC
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Which sound devices there are, two soft beeps, how loud the microphone is
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#define COBJMACROS
#include "pawtest.h"
#include <math.h>
#include <setupapi.h>
#include <mmsystem.h>
#include <initguid.h>
#include <objbase.h>
#include <mmdeviceapi.h>
#include <audioclient.h>

#define RATE    48000
#define PI      3.14159265358979

/* One second at a tenth of full loudness that comes and goes softly: nobody's ears get hurt */
static float
Tone(DWORD Frame, DWORD Rate, double Pitch)
{
    double t = (double)Frame / Rate, Loud = 0.1;

    if (t >= 1.0)
        return 0;
    if (t < 0.05)
        Loud *= t / 0.05;
    if (t > 0.8)
        Loud *= (1.0 - t) / 0.2;
    return (float)(Loud * sin(2 * PI * Pitch * t));
}

static int
ShowInterfaces(PCWSTR Name, const GUID *Guid)
{
    HDEVINFO hList;
    SP_DEVICE_INTERFACE_DATA Interface = { sizeof(Interface) };
    BYTE Room[1200];
    SP_DEVICE_INTERFACE_DETAIL_DATA_W *Detail = (SP_DEVICE_INTERFACE_DETAIL_DATA_W *)Room;
    int All, i, Count = 0;

    for (All = 0; All < 2; ++All)
    {
        hList = SetupDiGetClassDevsW(Guid, NULL, NULL, DIGCF_DEVICEINTERFACE | (All ? 0 : DIGCF_PRESENT));
        if (hList == INVALID_HANDLE_VALUE)
        {
            Out(L"%s, %s: can't be listed, error %lu", Name, All ? L"all" : L"present", GetLastError());
            continue;
        }
        for (i = 0; SetupDiEnumDeviceInterfaces(hList, NULL, Guid, i, &Interface); ++i)
        {
            Detail->cbSize = sizeof(*Detail);
            if (SetupDiGetDeviceInterfaceDetailW(hList, &Interface, Detail, sizeof(Room), NULL, NULL))
                Out(L"  flags %lX  %s", Interface.Flags, Detail->DevicePath);
            else
                Out(L"  flags %lX  no path, error %lu", Interface.Flags, GetLastError());
        }
        Out(L"%s, %s: %d", Name, All ? L"all" : L"present", i);
        if (!All)
            Count = i;
        SetupDiDestroyDeviceInfoList(hList);
    }
    return Count;
}

static void
ShowValues(PCWSTR Path, PCWSTR Only)
{
    WCHAR Name[256], Value[512];
    DWORD i, Letters, Bytes, Type;
    HKEY hKey;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_READ, &hKey))
        return;
    for (i = 0;; ++i)
    {
        Letters = _countof(Name);
        Bytes = sizeof(Value) - sizeof(WCHAR);
        ZeroMemory(Value, sizeof(Value));
        if (RegEnumValueW(hKey, i, Name, &Letters, NULL, &Type, (PBYTE)Value, &Bytes))
            break;
        if (Only && !wcsstr(Value, Only) && _wcsnicmp(Name, L"wave", 4) && _wcsnicmp(Name, L"mixer", 5) &&
            _wcsnicmp(Name, L"aux", 3))
            continue;
        if (Type == REG_DWORD)
            Out(L"  %s = %lu", Name, *(DWORD *)Value);
        else if (Type == REG_SZ || Type == REG_EXPAND_SZ)
            Out(L"  %s = %s", Name, Value);
    }
    RegCloseKey(hKey);
}

static void
ShowEndpoints(EDataFlow Flow, PCWSTR Name)
{
    IMMDeviceEnumerator *Enumerator = NULL;
    IMMDevice *Device = NULL;
    IAudioClient *Client = NULL;
    WAVEFORMATEX *Format = NULL;
    REFERENCE_TIME Usual = 0, Least = 0;
    HRESULT hr;

    hr = CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_INPROC_SERVER, &IID_IMMDeviceEnumerator, (void **)&Enumerator);
    if (SUCCEEDED(hr))
        hr = IMMDeviceEnumerator_GetDefaultAudioEndpoint(Enumerator, Flow, eConsole, &Device);
    if (SUCCEEDED(hr))
        hr = IMMDevice_Activate(Device, &IID_IAudioClient, CLSCTX_INPROC_SERVER, NULL, (void **)&Client);
    if (SUCCEEDED(hr))
        hr = IAudioClient_GetMixFormat(Client, &Format);
    if (SUCCEEDED(hr))
    {
        IAudioClient_GetDevicePeriod(Client, &Usual, &Least);
        Out(L"Modern %s: %lu Hz, %u channels, %u bits, period %I64u us (least %I64u)", Name, Format->nSamplesPerSec,
            Format->nChannels, Format->wBitsPerSample, Usual / 10, Least / 10);
        CoTaskMemFree(Format);
    }
    else
    {
        Out(L"Modern %s: none, result %08lX", Name, hr);
    }
    if (Client) IAudioClient_Release(Client);
    if (Device) IMMDevice_Release(Device);
    if (Enumerator) IMMDeviceEnumerator_Release(Enumerator);
}

void
CheckSound(void)
{
    static const GUID Audio = { 0x6994AD04, 0x93EF, 0x11D0, { 0xA3, 0xCC, 0x00, 0xA0, 0xC9, 0x22, 0x31, 0x96 } };
    static const GUID Wdmaud = { 0x3E227E76, 0x690D, 0x11D2, { 0x81, 0x61, 0x00, 0x00, 0xF8, 0x77, 0x5B, 0xF1 } };
    static const GUID Sysaudio = { 0xA7C7A5B1, 0x5AF3, 0x11D1, { 0x9C, 0xED, 0x00, 0xA0, 0x24, 0xBF, 0x04, 0x07 } };
    WAVEOUTCAPSW OutCaps;
    WAVEINCAPSW InCaps;
    MIXERCAPSW MixCaps;
    UINT i, Outs = waveOutGetNumDevs(), Ins = waveInGetNumDevs(), Mixers = mixerGetNumDevs();

    Out(L"Outputs %u, inputs %u, mixers %u", Outs, Ins, Mixers);
    for (i = 0; i < Outs; ++i)
    {
        if (!waveOutGetDevCapsW(i, &OutCaps, sizeof(OutCaps)))
            Out(L"  output %u: %s, %04X:%04X, formats %08lX, %u channels", i, OutCaps.szPname, OutCaps.wMid, OutCaps.wPid,
                OutCaps.dwFormats, OutCaps.wChannels);
    }
    for (i = 0; i < Ins; ++i)
    {
        if (!waveInGetDevCapsW(i, &InCaps, sizeof(InCaps)))
            Out(L"  input %u: %s, %04X:%04X, formats %08lX, %u channels", i, InCaps.szPname, InCaps.wMid, InCaps.wPid,
                InCaps.dwFormats, InCaps.wChannels);
    }
    for (i = 0; i < Mixers; ++i)
    {
        if (!mixerGetDevCapsW(i, &MixCaps, sizeof(MixCaps)))
            Out(L"  mixer %u: %s, %lu lines", i, MixCaps.szPname, MixCaps.cDestinations);
    }
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    ShowEndpoints(eRender, L"output");
    ShowEndpoints(eCapture, L"input");

    ShowInterfaces(L"KSCATEGORY_AUDIO", &Audio);
    ShowInterfaces(L"KSCATEGORY_WDMAUD", &Wdmaud);
    ShowInterfaces(L"KSCATEGORY_SYSAUDIO", &Sysaudio);

    Out(L"Drivers32:");
    ShowValues(L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Drivers32", L"wdmaud");
    Out(L"RunOnce, only what sound left there:");
    ShowValues(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\RunOnce", L"streamci.dll");
    Out(L"PawOS\\Sound:");
    ShowValues(L"SOFTWARE\\PawOS\\Sound", NULL);

    if (Outs)
        Result(RESULT_FINE, L"%u for listening, %u for talking", Outs, Ins);
    else
        Result(RESULT_LOOK, L"No sound output found");
}

static WAVEFORMATEX
Simple(WORD Channels)
{
    WAVEFORMATEX Format = { WAVE_FORMAT_PCM, Channels, RATE, RATE * 2 * Channels, 2 * Channels, 16, 0 };

    return Format;
}

void
CheckBeepOld(void)
{
    WAVEFORMATEX Format = Simple(2);
    WAVEHDR Header = { 0 };
    HWAVEOUT hWave;
    MMRESULT Error;
    short *Data = calloc(RATE, 2 * sizeof(short));
    DWORD i, Start;

    Error = waveOutOpen(&hWave, WAVE_MAPPER, &Format, 0, 0, CALLBACK_NULL);
    if (Error || !Data)
    {
        Result(RESULT_LOOK, L"The old way doesn't open (error %u)", Error);
        return;
    }
    for (i = 0; i < RATE; ++i)
        Data[2 * i] = Data[2 * i + 1] = (short)(32767 * Tone(i, RATE, 440));
    Header.lpData = (LPSTR)Data;
    Header.dwBufferLength = RATE * 2 * sizeof(short);
    waveOutPrepareHeader(hWave, &Header, sizeof(Header));
    Error = waveOutWrite(hWave, &Header, sizeof(Header));
    for (Start = GetTickCount(); !Error && !(Header.dwFlags & WHDR_DONE) && GetTickCount() - Start < 5000; )
        Sleep(20);
    i = GetTickCount() - Start;
    Out(L"waveOut: error %u, one second of sound took %lu ms, finished: %s", Error, i,
        Header.dwFlags & WHDR_DONE ? L"yes" : L"NO");
    Result(!Error && (Header.dwFlags & WHDR_DONE) ? RESULT_FINE : RESULT_LOOK,
           Error ? L"The old way refuses to play" : Header.dwFlags & WHDR_DONE ? L"Played" : L"It got stuck");
    waveOutReset(hWave);
    waveOutClose(hWave);
}

void
CheckBeepNew(void)
{
    IMMDeviceEnumerator *Enumerator = NULL;
    IMMDevice *Device = NULL;
    IAudioClient *Client = NULL;
    IAudioRenderClient *Render = NULL;
    WAVEFORMATEX *Format = NULL;
    UINT32 Frames = 0, Waiting, i, c;
    DWORD Played = 0, Start;
    BYTE *Data;
    BOOL Float;
    HRESULT hr;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    hr = CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_INPROC_SERVER, &IID_IMMDeviceEnumerator, (void **)&Enumerator);
    if (SUCCEEDED(hr))
        hr = IMMDeviceEnumerator_GetDefaultAudioEndpoint(Enumerator, eRender, eConsole, &Device);
    if (SUCCEEDED(hr))
        hr = IMMDevice_Activate(Device, &IID_IAudioClient, CLSCTX_INPROC_SERVER, NULL, (void **)&Client);
    if (SUCCEEDED(hr))
        hr = IAudioClient_GetMixFormat(Client, &Format);
    if (SUCCEEDED(hr))
        hr = IAudioClient_Initialize(Client, AUDCLNT_SHAREMODE_SHARED, 0, 2000000, 0, Format, NULL);
    if (SUCCEEDED(hr))
        hr = IAudioClient_GetBufferSize(Client, &Frames);
    if (SUCCEEDED(hr))
        hr = IAudioClient_GetService(Client, &IID_IAudioRenderClient, (void **)&Render);
    if (SUCCEEDED(hr) && (Format->wBitsPerSample != 32 && Format->wBitsPerSample != 16))
        hr = AUDCLNT_E_UNSUPPORTED_FORMAT;
    if (FAILED(hr))
    {
        Result(RESULT_LOOK, L"The new way doesn't open (%08lX)", hr);
        return;
    }
    /* Shared sound with 32 bits is always the kind with a point in it */
    Float = Format->wBitsPerSample == 32;
    Start = GetTickCount();
    IAudioClient_Start(Client);
    while (SUCCEEDED(hr) && Played < Format->nSamplesPerSec * 5 / 4 && GetTickCount() - Start < 5000)
    {
        hr = IAudioClient_GetCurrentPadding(Client, &Waiting);
        if (SUCCEEDED(hr) && Frames > Waiting &&
            SUCCEEDED(hr = IAudioRenderClient_GetBuffer(Render, Frames - Waiting, &Data)))
        {
            for (i = 0; i < Frames - Waiting; ++i, ++Played)
            {
                float Now = Tone(Played, Format->nSamplesPerSec, 660);

                for (c = 0; c < Format->nChannels; ++c)
                {
                    if (Float)
                        ((float *)Data)[i * Format->nChannels + c] = Now;
                    else
                        ((short *)Data)[i * Format->nChannels + c] = (short)(32767 * Now);
                }
            }
            hr = IAudioRenderClient_ReleaseBuffer(Render, Frames - Waiting, 0);
        }
        Sleep(20);
    }
    IAudioClient_Stop(Client);
    Out(L"WASAPI: result %08lX, %lu Hz, %u channels, buffer %u, %lu frames in %lu ms", hr, Format->nSamplesPerSec,
        Format->nChannels, Frames, Played, GetTickCount() - Start);
    if (FAILED(hr) || Played < Format->nSamplesPerSec)
        Result(RESULT_LOOK, L"The new way got stuck (%08lX)", hr);
    else
        Result(RESULT_FINE, L"Played");
}

/* Listens for two seconds and keeps one number: how loud it was. The sound itself is thrown away. */
void
CheckMicrophone(void)
{
    WAVEFORMATEX Format = Simple(1);
    WAVEHDR Header = { 0 };
    HWAVEIN hWave;
    MMRESULT Error;
    short *Data = calloc(RATE * 2, sizeof(short));
    DWORD i, Start, Got;
    int Peak = 0;

    Error = waveInOpen(&hWave, WAVE_MAPPER, &Format, 0, 0, CALLBACK_NULL);
    if (Error || !Data)
    {
        Result(RESULT_LOOK, L"No microphone opens (error %u)", Error);
        return;
    }
    Header.lpData = (LPSTR)Data;
    Header.dwBufferLength = RATE * 2 * sizeof(short);
    waveInPrepareHeader(hWave, &Header, sizeof(Header));
    waveInAddBuffer(hWave, &Header, sizeof(Header));
    Error = waveInStart(hWave);
    for (Start = GetTickCount(); !Error && !(Header.dwFlags & WHDR_DONE) && GetTickCount() - Start < 5000; )
        Sleep(20);
    Got = Header.dwBytesRecorded / sizeof(short);
    for (i = 0; i < Got && i < RATE * 2; ++i)
        Peak = max(Peak, abs(Data[i]));
    ZeroMemory(Data, RATE * 2 * sizeof(short));
    waveInReset(hWave);
    waveInClose(hWave);
    Out(L"waveIn: error %u, %lu of %u samples, loudest %d of 32767", Error, Got, RATE * 2, Peak);
    if (!Got)
        Result(RESULT_LOOK, L"Nothing came in");
    else if (Peak < 200)
        Result(RESULT_LOOK, L"Only silence came in");
    else
        Result(RESULT_FINE, L"It hears something (%d of 100)", Peak * 100 / 32767);
}
