/*
 * PROJECT:     PawOS Winlogon
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Sounds and questions of StickyKeys and the other accessibility features
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Win32k recognizes the keys (win32ss/user/ntuser/accessibility.c) and tells us with
 * LN_ACCESSNOTIFY what to play or start.
 */

/* INCLUDES *****************************************************************/

#include "winlogon.h"

#include <math.h>
#include <mmsystem.h>
#include <userenv.h>

/* SOUNDS *******************************************************************/

#define SAMPLE_RATE 22050

typedef struct _NOTE
{
    WORD wFrequency;    /* 0 = end */
    WORD wStart;        /* Milliseconds */
    WORD wLength;
} NOTE;

/* Short wooden knocks, like the other sounds of PawOS */
static const NOTE Sounds[][4] =
{
    { { 0 } },
    { { 1047,   0, 130 }, { 0 } },                                          /* ACCESS_SOUND_HIGH */
    { {  523,   0, 150 }, { 0 } },                                          /* ACCESS_SOUND_LOW */
    { {  523,   0,  60 }, { 784,  70, 120 }, { 0 } },                       /* ACCESS_SOUND_LATCH */
    { { 1800,   0,  15 }, { 0 } },                                          /* ACCESS_SOUND_CLICK */
    { {  523,   0, 110 }, { 659, 110, 110 }, { 1047, 220, 200 }, { 0 } },   /* ACCESS_SOUND_ON */
    { { 1047,   0, 110 }, { 659, 110, 110 }, {  523, 220, 200 }, { 0 } },   /* ACCESS_SOUND_OFF */
};

#pragma pack(push, 1)
typedef struct _WAVE_FILE
{
    CHAR Riff[4];
    DWORD cbRiff;
    CHAR WaveFmt[8];
    DWORD cbFormat;
    PCMWAVEFORMAT Format;
    CHAR Data[4];
    DWORD cbData;
    SHORT Samples[ANYSIZE_ARRAY];
} WAVE_FILE, *PWAVE_FILE;
#pragma pack(pop)

/* They stay in memory, because they play while we go on */
static PWAVE_FILE Waves[sizeof(Sounds) / sizeof(Sounds[0])];

static PWAVE_FILE
MakeWave(
    _In_ const NOTE *Notes)
{
    PWAVE_FILE Wave;
    const NOTE *Note;
    DWORD cSamples = 0, cbData, i, iStart, cNote;

    for (Note = Notes; Note->wFrequency; Note++)
        cSamples = max(cSamples, (Note->wStart + Note->wLength) * SAMPLE_RATE / 1000);

    cbData = cSamples * sizeof(SHORT);
    Wave = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, FIELD_OFFSET(WAVE_FILE, Samples) + cbData);
    if (!Wave)
        return NULL;

    CopyMemory(Wave->Riff, "RIFF", 4);
    Wave->cbRiff = FIELD_OFFSET(WAVE_FILE, Samples) - FIELD_OFFSET(WAVE_FILE, WaveFmt) + cbData;
    CopyMemory(Wave->WaveFmt, "WAVEfmt ", 8);
    Wave->cbFormat = sizeof(Wave->Format);
    Wave->Format.wf.wFormatTag = WAVE_FORMAT_PCM;
    Wave->Format.wf.nChannels = 1;
    Wave->Format.wf.nSamplesPerSec = SAMPLE_RATE;
    Wave->Format.wf.nAvgBytesPerSec = SAMPLE_RATE * sizeof(SHORT);
    Wave->Format.wf.nBlockAlign = sizeof(SHORT);
    Wave->Format.wBitsPerSample = 16;
    CopyMemory(Wave->Data, "data", 4);
    Wave->cbData = cbData;

    for (Note = Notes; Note->wFrequency; Note++)
    {
        iStart = Note->wStart * SAMPLE_RATE / 1000;
        cNote = Note->wLength * SAMPLE_RATE / 1000;
        for (i = 0; i < cNote; i++)
        {
            double t = (double)i / SAMPLE_RATE;
            double w = 2 * 3.14159265358979 * Note->wFrequency * t;
            /* Fades out by itself, and is silent at the very end */
            double Volume = exp(-4.0 * i / cNote) * (1.0 - (double)i / cNote);

            Wave->Samples[iStart + i] = (SHORT)(9000 * Volume * (sin(w) + 0.25 * sin(4 * w) * Volume));
        }
    }
    return Wave;
}

static
VOID
PlayAccessSound(
    _In_ UINT uSound)
{
    typedef BOOL (WINAPI *PLAYSOUNDW)(LPCWSTR, HMODULE, DWORD);
    static PLAYSOUNDW pPlaySoundW;

    if (uSound == 0 || uSound >= ARRAYSIZE(Sounds))
        return;

    if (!pPlaySoundW)
    {
        HMODULE hWinmm = LoadLibraryW(L"winmm.dll");
        if (hWinmm)
            pPlaySoundW = (PLAYSOUNDW)GetProcAddress(hWinmm, "PlaySoundW");
    }

    if (!Waves[uSound])
        Waves[uSound] = MakeWave(Sounds[uSound]);

    if (pPlaySoundW && Waves[uSound])
        pPlaySoundW((LPCWSTR)Waves[uSound], NULL, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
}

/* QUESTIONS ****************************************************************/

/* Starts a program of ours for the person who is logged on */
BOOL
StartUserProgram(
    _In_ PWLSESSION Session,
    _In_ PCWSTR CommandLine)
{
    WCHAR szCommand[MAX_PATH];
    STARTUPINFOW StartupInfo;
    PROCESS_INFORMATION ProcessInfo;
    LPVOID lpEnvironment;
    UINT cch;
    BOOL bRet;

    /* Nobody there, or the PC is locked. The live CD and Setup never log on, they just run */
    if (Session->LogonState != STATE_LOGGED_ON && GetSetupType() == 0)
        return FALSE;

    cch = GetSystemDirectoryW(szCommand, ARRAYSIZE(szCommand));
    if (cch == 0 || cch >= ARRAYSIZE(szCommand) ||
        FAILED(StringCchCatW(szCommand, ARRAYSIZE(szCommand), L"\\")) ||
        FAILED(StringCchCatW(szCommand, ARRAYSIZE(szCommand), CommandLine)))
    {
        return FALSE;
    }

    if (Session->UserToken)
    {
        if (!Session->Gina.Functions.WlxStartApplication ||
            !CreateEnvironmentBlock(&lpEnvironment, Session->UserToken, TRUE))
        {
            return FALSE;
        }
        bRet = Session->Gina.Functions.WlxStartApplication(Session->Gina.Context,
                                                           L"Default",
                                                           lpEnvironment,
                                                           szCommand);
        DestroyEnvironmentBlock(lpEnvironment);
        return bRet;
    }

    /* The live CD and Setup: everything runs as us */
    ZeroMemory(&StartupInfo, sizeof(StartupInfo));
    StartupInfo.cb = sizeof(StartupInfo);
    StartupInfo.lpDesktop = L"WinSta0\\Default";
    bRet = CreateProcessW(NULL, szCommand, NULL, NULL, FALSE, 0, NULL, NULL, &StartupInfo, &ProcessInfo);
    if (bRet)
    {
        CloseHandle(ProcessInfo.hThread);
        CloseHandle(ProcessInfo.hProcess);
    }
    return bRet;
}

/* Turns a feature on where nobody can be asked: before logging on, or on a locked PC */
static
VOID
TurnOnWithoutAsking(
    _In_ UINT uFeature)
{
    STICKYKEYS StickyKeys = { sizeof(StickyKeys) };
    FILTERKEYS FilterKeys = { sizeof(FilterKeys) };
    MOUSEKEYS MouseKeys = { sizeof(MouseKeys) };
    TOGGLEKEYS ToggleKeys = { sizeof(ToggleKeys) };

    switch (uFeature)
    {
        case ACCESS_STICKYKEYS:
            if (SystemParametersInfoW(SPI_GETSTICKYKEYS, sizeof(StickyKeys), &StickyKeys, 0))
            {
                StickyKeys.dwFlags |= SKF_STICKYKEYSON;
                SystemParametersInfoW(SPI_SETSTICKYKEYS, sizeof(StickyKeys), &StickyKeys, 0);
            }
            break;

        case ACCESS_FILTERKEYS:
            if (SystemParametersInfoW(SPI_GETFILTERKEYS, sizeof(FilterKeys), &FilterKeys, 0))
            {
                FilterKeys.dwFlags |= FKF_FILTERKEYSON;
                SystemParametersInfoW(SPI_SETFILTERKEYS, sizeof(FilterKeys), &FilterKeys, 0);
            }
            break;

        case ACCESS_MOUSEKEYS:
            if (SystemParametersInfoW(SPI_GETMOUSEKEYS, sizeof(MouseKeys), &MouseKeys, 0))
            {
                MouseKeys.dwFlags |= MKF_MOUSEKEYSON;
                SystemParametersInfoW(SPI_SETMOUSEKEYS, sizeof(MouseKeys), &MouseKeys, 0);
            }
            break;

        case ACCESS_TOGGLEKEYS:
            if (SystemParametersInfoW(SPI_GETTOGGLEKEYS, sizeof(ToggleKeys), &ToggleKeys, 0))
            {
                ToggleKeys.dwFlags |= TKF_TOGGLEKEYSON;
                SystemParametersInfoW(SPI_SETTOGGLEKEYS, sizeof(ToggleKeys), &ToggleKeys, 0);
            }
            break;
    }
}

/* FUNCTIONS ****************************************************************/

VOID
HandleAccessNotify(
    _In_ PWLSESSION Session,
    _In_ LPARAM lParam)
{
    WCHAR szCommand[32];
    UINT uValue = (UINT)lParam & ACCESSNOTIFY_VALUE;

    switch (lParam & ~(LPARAM)ACCESSNOTIFY_VALUE)
    {
        case ACCESSNOTIFY_SOUND:
            PlayAccessSound(uValue);
            break;

        case ACCESSNOTIFY_ASK:
            StringCchPrintfW(szCommand, ARRAYSIZE(szCommand), L"sethc.exe %u", uValue);
            if (!StartUserProgram(Session, szCommand))
                TurnOnWithoutAsking(uValue);
            break;

        case ACCESSNOTIFY_CONTRAST:
            /* It looks up itself if high contrast is on or off */
            StartUserProgram(Session, L"rundll32.exe desk.cpl,HighContrast");
            break;
    }
}

/* EOF */
