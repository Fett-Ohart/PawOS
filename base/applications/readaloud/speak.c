/*
 * PROJECT:     PawOS Read Aloud
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later), as eSpeak NG
 * PURPOSE:     Turns text into sound: eSpeak NG makes the voice, waveOut plays it
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * One thread speaks. Say() only leaves the text for it, so the one who watches the
 * screen never waits. New text that interrupts silences the old one at once.
 */

#include "readaloud.h"

#include <espeak-ng/speak_lib.h>

#define BUFFERS     4
#define BUFFER_MS   60

static CRITICAL_SECTION s_Lock;
static HANDLE s_hWork, s_hBuffer, s_hThread;
static WCHAR s_Text[SPEECH_MAX];
static volatile BOOL s_Stop, s_Quit;
static INT s_Speed = 40;

static HWAVEOUT s_hWave;
static WAVEHDR s_Header[BUFFERS];
static PBYTE s_Data[BUFFERS];
static UINT s_Next;
static INT s_Rate;

/* Called by eSpeak NG with a piece of sound. Not 0 stops it. */
static int
VoiceCallback(short *Wave, int Samples, espeak_EVENT *Events)
{
    WAVEHDR *Header;

    UNREFERENCED_PARAMETER(Events);

    if (s_Stop || s_Quit)
        return 1;
    if (!Wave || Samples <= 0)
        return 0;

    Header = &s_Header[s_Next];
    while (Header->dwFlags & WHDR_INQUEUE)
    {
        if (WaitForSingleObject(s_hBuffer, 2000) != WAIT_OBJECT_0)
            return 1; /* The sound device hangs or is gone */
        if (s_Stop || s_Quit)
            return 1;
    }

    Samples = min(Samples, s_Rate * BUFFER_MS * 2 / 1000);
    CopyMemory(s_Data[s_Next], Wave, Samples * sizeof(short));
    Header->dwBufferLength = Samples * sizeof(short);
    if (waveOutWrite(s_hWave, Header, sizeof(*Header)) != MMSYSERR_NOERROR)
        return 1;

    s_Next = (s_Next + 1) % BUFFERS;
    return 0;
}

static BOOL
WaveOpen(VOID)
{
    WAVEFORMATEX Format = { WAVE_FORMAT_PCM, 1, s_Rate, s_Rate * 2, 2, 16, 0 };
    UINT i;

    if (s_hWave)
        return TRUE;

    if (waveOutOpen(&s_hWave, WAVE_MAPPER, &Format, (DWORD_PTR)s_hBuffer, 0, CALLBACK_EVENT) != MMSYSERR_NOERROR)
    {
        s_hWave = NULL;
        return FALSE;
    }

    for (i = 0; i < BUFFERS; i++)
    {
        ZeroMemory(&s_Header[i], sizeof(s_Header[i]));
        s_Header[i].lpData = (PSTR)s_Data[i];
        s_Header[i].dwBufferLength = s_Rate * BUFFER_MS * 2 / 1000 * sizeof(short);
        waveOutPrepareHeader(s_hWave, &s_Header[i], sizeof(s_Header[i]));
    }
    s_Next = 0;
    return TRUE;
}

static VOID
WaveClose(VOID)
{
    UINT i;

    if (!s_hWave)
        return;
    waveOutReset(s_hWave);
    for (i = 0; i < BUFFERS; i++)
        waveOutUnprepareHeader(s_hWave, &s_Header[i], sizeof(s_Header[i]));
    waveOutClose(s_hWave);
    s_hWave = NULL;
}

static unsigned __stdcall
VoiceThread(void *Context)
{
    static WCHAR Text[SPEECH_MAX];
    static char Utf8[SPEECH_MAX * 3];

    UNREFERENCED_PARAMETER(Context);

    while (!s_Quit)
    {
        /* Let go of the sound device after a while of silence */
        if (WaitForSingleObject(s_hWork, 10000) == WAIT_TIMEOUT)
        {
            WaveClose();
            continue;
        }

        for (;;)
        {
            BOOL Interrupted;

            EnterCriticalSection(&s_Lock);
            StringCchCopyW(Text, ARRAYSIZE(Text), s_Text);
            s_Text[0] = UNICODE_NULL;
            Interrupted = s_Stop;
            s_Stop = FALSE;
            LeaveCriticalSection(&s_Lock);

            if (Interrupted && s_hWave)
            {
                waveOutReset(s_hWave);
                s_Next = 0;
            }
            if (s_Quit || !Text[0] || !WaveOpen())
                break;

            espeak_SetParameter(espeakRATE, 120 + s_Speed * 3, 0);
            WideCharToMultiByte(CP_UTF8, 0, Text, -1, Utf8, sizeof(Utf8), NULL, NULL);
            espeak_Synth(Utf8, strlen(Utf8) + 1, 0, POS_CHARACTER, 0, espeakCHARS_UTF8, NULL, NULL);
        }
    }

    WaveClose();
    return 0;
}

/* The language of the desktop, else American English */
static VOID
ChooseVoice(VOID)
{
    WCHAR Language[16], Country[16];
    LCID Locale = MAKELCID(GetUserDefaultUILanguage(), SORT_DEFAULT);
    char Name[40];

    if (GetLocaleInfoW(Locale, LOCALE_SISO639LANGNAME, Language, ARRAYSIZE(Language)) &&
        GetLocaleInfoW(Locale, LOCALE_SISO3166CTRYNAME, Country, ARRAYSIZE(Country)))
    {
        StringCchPrintfA(Name, ARRAYSIZE(Name), "%S-%S", Language, Country);
        _strlwr(Name);
        if (espeak_SetVoiceByName(Name) == EE_OK)
            return;
        StringCchPrintfA(Name, ARRAYSIZE(Name), "%S", Language);
        if (espeak_SetVoiceByName(Name) == EE_OK)
            return;
    }
    espeak_SetVoiceByName("en-us");
}

VOICE_STATE
VoiceOpen(VOID)
{
    WCHAR Path[MAX_PATH];
    char PathA[MAX_PATH];
    UINT i;

    /* The voices lie in a folder beside us: system32\speech */
    GetModuleFileNameW(NULL, Path, ARRAYSIZE(Path));
    *(wcsrchr(Path, L'\\') + 1) = UNICODE_NULL;
    StringCchCatW(Path, ARRAYSIZE(Path), L"speech");
    WideCharToMultiByte(CP_ACP, 0, Path, -1, PathA, sizeof(PathA), NULL, NULL);

    s_Rate = espeak_Initialize(AUDIO_OUTPUT_SYNCHRONOUS, BUFFER_MS, PathA, espeakINITIALIZE_DONT_EXIT);
    if (s_Rate <= 0)
        return VoiceNoData;
    espeak_SetSynthCallback(VoiceCallback);
    ChooseVoice();

    for (i = 0; i < BUFFERS; i++)
    {
        s_Data[i] = HeapAlloc(GetProcessHeap(), 0, s_Rate * BUFFER_MS * 2 / 1000 * sizeof(short));
        if (!s_Data[i])
            return VoiceNoData;
    }

    InitializeCriticalSection(&s_Lock);
    s_hWork = CreateEventW(NULL, FALSE, FALSE, NULL);
    s_hBuffer = CreateEventW(NULL, FALSE, FALSE, NULL);
    s_hThread = (HANDLE)_beginthreadex(NULL, 0, VoiceThread, NULL, 0, NULL);

    return waveOutGetNumDevs() ? VoiceReady : VoiceNoSound;
}

VOID
VoiceClose(VOID)
{
    if (!s_hThread)
        return;
    s_Quit = TRUE;
    SetEvent(s_hBuffer);
    SetEvent(s_hWork);
    WaitForSingleObject(s_hThread, 3000);
}

VOID
VoiceSpeed(INT Percent)
{
    s_Speed = Percent;
}

VOID
Say(PCWSTR Text, BOOL Interrupt)
{
    if (!s_hThread || !Text || !*Text)
        return;

    EnterCriticalSection(&s_Lock);
    if (Interrupt)
    {
        s_Stop = TRUE;
        s_Text[0] = UNICODE_NULL;
    }
    else if (s_Text[0])
    {
        StringCchCatW(s_Text, ARRAYSIZE(s_Text), L". ");
    }
    StringCchCatW(s_Text, ARRAYSIZE(s_Text), Text);
    LeaveCriticalSection(&s_Lock);

    SetEvent(s_hBuffer);
    SetEvent(s_hWork);
}

VOID
Hush(VOID)
{
    if (!s_hThread)
        return;

    EnterCriticalSection(&s_Lock);
    s_Stop = TRUE;
    s_Text[0] = UNICODE_NULL;
    LeaveCriticalSection(&s_Lock);
    SetEvent(s_hBuffer);
    SetEvent(s_hWork);
}
