/*
 * PROJECT:     PawOS Audio Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Plays eight channels (7.1) on two, as real surround sound in headphones
 * COPYRIGHT:   Copyright 2026 PawOS contributors
 *
 * The University of York measured with a dummy head what a sound from each
 * direction becomes at the two ears (SADIE II, see surround/UPSTREAM.md).
 * Every speaker's sound goes through the pair for its direction, and what
 * arrives at an ear is added up. The idea and the table come from Lantern
 * Audio, where the same is done for Linux.
 */

#define WIN32_NO_STATUS
#include "audiosrv.h"
#include "surround.h"
#include "resource.h"

#include <winreg.h>
#include <winioctl.h>
#include <mmsystem.h>
#include <setupapi.h>
#include <ks.h>
#include <ksmedia.h>
#include <math.h>
#if defined(__SSE__) || defined(_M_AMD64)
#include <xmmintrin.h>
#define USE_SSE
#endif

#define NDEBUG
#include <debug.h>

#define TAPS            256
#define SPEAKERS        7
#define BASS            3
#define BASS_GAIN       0.5f
#define BLEND_FRAMES    12000.0f    /* A quarter of a second from one way to the other */

const float SurroundPlain[SURROUND_CHANNELS][2] =
{
    { 1.0f, 0.0f }, { 0.0f, 1.0f }, { 0.7071f, 0.7071f }, { 0.5f, 0.5f },
    { 0.7071f, 0.0f }, { 0.0f, 0.7071f }, { 0.7071f, 0.0f }, { 0.0f, 0.7071f }
};

/* Which of the eight channels each speaker of the table is */
static const UCHAR SpeakerChannel[SPEAKERS] = { 0, 1, 2, 4, 5, 6, 7 };

/* By speaker and ear, last sample first, so that it lies the way the sound does */
static float Ears[SPEAKERS][2][TAPS];
static BOOL HaveEars;

/* The last sound of each channel, with the new part after it */
static float Past[SURROUND_CHANNELS][TAPS + SURROUND_MAX_FRAMES];
static ULONG Silent[SURROUND_CHANNELS] = { TAPS, TAPS, TAPS, TAPS, TAPS, TAPS, TAPS, TAPS };
static float Blend;     /* 0: plain, 1: surround */

BOOL
SurroundInit(VOID)
{
    HRSRC Resource = FindResourceW(NULL, MAKEINTRESOURCEW(IDR_SURROUND), (LPCWSTR)RT_RCDATA);
    HGLOBAL Loaded;
    const float *Table;
    ULONG s, e, i;

    if (!Resource || SizeofResource(NULL, Resource) != sizeof(Ears))
        return FALSE;
    Loaded = LoadResource(NULL, Resource);
    Table = Loaded ? LockResource(Loaded) : NULL;
    if (!Table)
        return FALSE;

    for (s = 0; s < SPEAKERS; s++)
    {
        for (e = 0; e < 2; e++)
        {
            for (i = 0; i < TAPS; i++)
                Ears[s][e][TAPS - 1 - i] = *Table++;
        }
    }
    HaveEars = TRUE;
    return TRUE;
}

BOOL
SurroundBusy(VOID)
{
    ULONG c;

    for (c = 0; c < SURROUND_CHANNELS; c++)
    {
        if (Silent[c] < TAPS)
            return TRUE;
    }
    return FALSE;
}

/* Both ears at once: Sound holds the TAPS samples up to the one that's due */
static VOID
Hear(const float *Sound, float (*Ear)[TAPS], float *Out)
{
    ULONG i;
#ifdef USE_SSE
    __m128 Left = _mm_setzero_ps(), Right = _mm_setzero_ps(), Piece;
    float Sum[4];

    for (i = 0; i < TAPS; i += 4)
    {
        Piece = _mm_loadu_ps(&Sound[i]);
        Left = _mm_add_ps(Left, _mm_mul_ps(Piece, _mm_loadu_ps(&Ear[0][i])));
        Right = _mm_add_ps(Right, _mm_mul_ps(Piece, _mm_loadu_ps(&Ear[1][i])));
    }
    _mm_storeu_ps(Sum, Left);
    Out[0] += Sum[0] + Sum[1] + Sum[2] + Sum[3];
    _mm_storeu_ps(Sum, Right);
    Out[1] += Sum[0] + Sum[1] + Sum[2] + Sum[3];
#else
    float Left = 0.0f, Right = 0.0f;

    for (i = 0; i < TAPS; i++)
    {
        Left += Sound[i] * Ear[0][i];
        Right += Sound[i] * Ear[1][i];
    }
    Out[0] += Left;
    Out[1] += Right;
#endif
}

VOID
SurroundMix(const float *Input, float *Output, ULONG Frames, BOOL Headphones)
{
    static float Around[SURROUND_MAX_FRAMES][2];
    float Target = Headphones && HaveEars ? 1.0f : 0.0f, Step, Part;
    BOOL Need = Target > 0.0f || Blend > 0.0f;
    ULONG c, s, i;

    if (Frames > SURROUND_MAX_FRAMES)
        return;

    memset(Around, 0, sizeof(Around));

    for (c = 0; c < SURROUND_CHANNELS; c++)
    {
        float *New = Past[c] + TAPS;
        BOOL Heard = FALSE;

        /* The caller leaves out what isn't a number */
        for (i = 0; i < Frames; i++)
        {
            New[i] = Input[i * SURROUND_CHANNELS + c];
            if (New[i] != 0.0f)
                Heard = TRUE;
        }
        if (Heard)
            Silent[c] = 0;
    }

    for (s = 0; Need && s < SPEAKERS; s++)
    {
        c = SpeakerChannel[s];
        if (Silent[c] >= TAPS)
            continue;
        for (i = 0; i < Frames; i++)
            Hear(&Past[c][i + 1], Ears[s], Around[i]);
    }

    Step = Blend < Target ? 1.0f / BLEND_FRAMES : -1.0f / BLEND_FRAMES;
    for (i = 0; i < Frames; i++)
    {
        float Plain[2] = { 0.0f, 0.0f }, Bass = Past[BASS][TAPS + i] * BASS_GAIN;

        if (Blend != Target)
        {
            Blend += Step;
            if (Blend < 0.0f || Blend > 1.0f)
                Blend = Target;
        }
        Part = Blend;

        if (Part < 1.0f)
        {
            for (c = 0; c < SURROUND_CHANNELS; c++)
            {
                Plain[0] += Past[c][TAPS + i] * SurroundPlain[c][0];
                Plain[1] += Past[c][TAPS + i] * SurroundPlain[c][1];
            }
        }
        Output[i * 2] += Part * (Around[i][0] + Bass) + (1.0f - Part) * Plain[0];
        Output[i * 2 + 1] += Part * (Around[i][1] + Bass) + (1.0f - Part) * Plain[1];
    }

    for (c = 0; c < SURROUND_CHANNELS; c++)
    {
        if (Silent[c] < TAPS)
        {
            memmove(Past[c], Past[c] + Frames, TAPS * sizeof(float));
            for (i = 0; i < TAPS && Past[c][i] == 0.0f; i++) ;
            Silent[c] = i;
        }
    }
}

/* WHAT IS PLUGGED IN *********************************************************/

static const GUID PinSet = { STATIC_KSPROPSETID_Pin };
static const GUID JackSet = { STATIC_KSPROPSETID_Jack };

/* KSP_PIN and what comes back, see KSPROPERTY_JACK_DESCRIPTION */
static BOOL
SpeakersOf(HANDLE Filter, PBOOL Known)
{
    struct
    {
        KSMULTIPLE_ITEM Item;
        KSJACK_DESCRIPTION Jacks[16];
    } Reply;
    KSP_PIN Request;
    ULONG Pins = 0, Pin, Length, i;
    BOOL BuiltIn = FALSE, Outside = FALSE;

    memset(&Request, 0, sizeof(Request));
    Request.Property.Set = PinSet;
    Request.Property.Id = KSPROPERTY_PIN_CTYPES;
    Request.Property.Flags = KSPROPERTY_TYPE_GET;
    if (!DeviceIoControl(Filter, IOCTL_KS_PROPERTY, &Request, sizeof(KSPROPERTY),
                         &Pins, sizeof(Pins), &Length, NULL))
    {
        return FALSE;
    }

    for (Pin = 0; Pin < Pins && Pin < 32; Pin++)
    {
        memset(&Request, 0, sizeof(Request));
        Request.Property.Set = JackSet;
        Request.Property.Id = KSPROPERTY_JACK_DESCRIPTION;
        Request.Property.Flags = KSPROPERTY_TYPE_GET;
        Request.PinId = Pin;
        if (!DeviceIoControl(Filter, IOCTL_KS_PROPERTY, &Request, sizeof(Request),
                             &Reply, sizeof(Reply), &Length, NULL) ||
            Length < sizeof(Reply.Item))
        {
            continue;
        }

        for (i = 0; i < Reply.Item.Count && i < RTL_NUMBER_OF(Reply.Jacks); i++)
        {
            *Known = TRUE;
            if (Reply.Jacks[i].PortConnection == ePortConnIntegratedDevice)
                BuiltIn = TRUE;
            else if (Reply.Jacks[i].IsConnected)
                Outside = TRUE;
        }
    }
    return BuiltIn && !Outside;
}

BOOL
BuiltInSpeakersPlay(BOOL Usb)
{
    static const GUID Audio = { STATIC_KSCATEGORY_AUDIO };
    SP_DEVICE_INTERFACE_DATA Interface;
    union
    {
        SP_DEVICE_INTERFACE_DETAIL_DATA_W Data;
        UCHAR Bytes[sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W) + 512 * sizeof(WCHAR)];
    } Detail;
    BOOL Result = FALSE, Known = FALSE;
    HDEVINFO Devices;
    HANDLE Filter;
    PWSTR Name;
    ULONG i;

    Devices = SetupDiGetClassDevsW(&Audio, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (Devices == INVALID_HANDLE_VALUE)
        return FALSE;

    Interface.cbSize = sizeof(Interface);
    for (i = 0; !Known && SetupDiEnumDeviceInterfaces(Devices, NULL, &Audio, i, &Interface); i++)
    {
        Detail.Data.cbSize = sizeof(Detail.Data);
        if (!SetupDiGetDeviceInterfaceDetailW(Devices, &Interface, &Detail.Data, sizeof(Detail), NULL, NULL))
            continue;
        /* The part of the card that knows about its jacks, not the one that plays */
        Name = wcsrchr(Detail.Data.DevicePath, L'\\');
        if (!Name || _wcsicmp(Name + 1, L"Topology"))
            continue;
        /* Only the card that plays */
        if ((_wcsnicmp(Detail.Data.DevicePath, L"\\\\?\\usb#", 8) == 0) != !!Usb)
            continue;
        Filter = CreateFileW(Detail.Data.DevicePath, GENERIC_READ | GENERIC_WRITE,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (Filter == INVALID_HANDLE_VALUE)
            continue;
        Result = SpeakersOf(Filter, &Known);
        CloseHandle(Filter);
    }
    SetupDiDestroyDeviceInfoList(Devices);
    return Known && Result;
}
