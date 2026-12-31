/*
 * PROJECT:     PawOS 3D
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     XAudio2 the way games start it: without a sound device it must say no, not crash
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * x86_64-w64-mingw32-gcc -O2 -s -static soundcheck.c -o soundcheck.exe -lole32
 * soundcheck [xaudio2_8.dll|xaudio2_9.dll] : plays a second of a 440 Hz tone when there is a device
 */
#define COBJMACROS
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <xaudio2.h>
#include <math.h>
#include <stdio.h>

int main(int n, char **a)
{
    const char *name = n > 1 ? a[1] : "xaudio2_9.dll";
    HRESULT (WINAPI *make)(IXAudio2 **, UINT32, UINT32);
    HMODULE m = LoadLibraryA(name);
    IXAudio2MasteringVoice *master = (void *)1;
    IXAudio2SourceVoice *voice;
    XAUDIO2_BUFFER b = { 0 };
    XAUDIO2_VOICE_STATE state;
    WAVEFORMATEX f = { WAVE_FORMAT_PCM, 1, 44100, 88200, 2, 16, 0 };
    static short tone[44100];
    IXAudio2 *x;
    unsigned long long played = 0;
    HRESULT hr;

    make = m ? (void *)GetProcAddress(m, "XAudio2Create") : NULL;
    if (!make) { printf("soundcheck: WRONG, %s has no XAudio2Create (error %lu)\n", name, GetLastError()); return 1; }
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    hr = make(&x, 0, XAUDIO2_DEFAULT_PROCESSOR);
    printf("XAudio2Create %lx\n", hr);
    if (FAILED(hr)) return 1;
    hr = IXAudio2_CreateMasteringVoice(x, &master, XAUDIO2_DEFAULT_CHANNELS, XAUDIO2_DEFAULT_SAMPLERATE, 0, NULL, NULL, AudioCategory_GameEffects);
    printf("CreateMasteringVoice %lx\n", hr);
    if (FAILED(hr))
    {
        hr = IXAudio2_CreateMasteringVoice(x, &master, 2, 48000, 0, NULL, NULL, AudioCategory_GameEffects);
        printf("CreateMasteringVoice with a format %lx\n", hr);
        IXAudio2_Release(x);
        printf("soundcheck: right, no sound device and no crash\n");
        return 0;
    }
    for (int i = 0; i < 44100; i++) tone[i] = (short)(8000 * sin(i * 440 * 6.2831853 / 44100));
    b.AudioBytes = sizeof(tone); b.pAudioData = (BYTE *)tone; b.Flags = XAUDIO2_END_OF_STREAM;
    hr = IXAudio2_CreateSourceVoice(x, &voice, &f, 0, 2.0f, NULL, NULL, NULL);
    printf("CreateSourceVoice %lx\n", hr);
    IXAudio2SourceVoice_SubmitSourceBuffer(voice, &b, NULL);
    IXAudio2SourceVoice_Start(voice, 0, 0);
    for (int i = 0; i < 50; i++) { Sleep(100); IXAudio2SourceVoice_GetState(voice, &state, 0); if (!state.BuffersQueued) break; played = state.SamplesPlayed; }
    printf("soundcheck: %s, at least %llu of 44100 samples played\n", state.BuffersQueued ? "WRONG" : "right", played);
    return !!state.BuffersQueued;
}
