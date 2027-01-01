/*
 * PROJECT:     PawOS Audio Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Audio engine: mixes the sound of all programs, records for them
 * COPYRIGHT:   Copyright 2026 PawOS contributors
 *
 * The sound card drivers play one stream at a time. This engine is that one
 * stream: programs that use mmdevapi hand their sound to it (audioengine.h),
 * and it plays the sum. While nobody plays, it leaves the device to programs
 * that use the old functions (waveOut).
 */

#define WIN32_NO_STATUS
#include "audiosrv.h"
#include "devices.h"
#include "remember.h"
#include "surround.h"

#define NTOS_MODE_USER
#include <ndk/rtlfuncs.h>
#include <mmsystem.h>
#include <sddl.h>
#include <winerror.h>
#include <winreg.h>
#include <audiosrv/audioengine.h>

/* Not in our headers yet */
WINADVAPI BOOL WINAPI IsTokenRestricted(HANDLE Token);

#define NDEBUG
#include <debug.h>

#define ENGINE_RATE         48000
#define PERIOD_FRAMES       (ENGINE_RATE / 100)
#define PLAY_BUFFERS_MIN    4
#define PLAY_BUFFERS_MAX    12
#define DELAY_PERIODS_MAX   50      /* How much later a device that took over may play, in periods */
#define IN_BUFFERS          max(PLAY_BUFFERS_MAX, DELAY_PERIODS_MAX)
#define RECORD_BUFFERS      8
#define MAX_CONNECTIONS     256
#define MAX_SESSIONS        256
#define MAX_RING_FRAMES     (ENGINE_RATE * 10)
#define IDLE_CLOSE_MS       10000   /* Silence goes on that long, or each click would start and stop the chip */
#define RETRY_MS            500
#define JACK_CHECK_MS       700
#define LOOK_MS             2000    /* For users who sign out */
#define CHANGE_WAIT_MS      400     /* A headset arrives in several parts */

C_ASSERT(AE_SURROUND == SURROUND_CHANNELS);
C_ASSERT(PERIOD_FRAMES <= SURROUND_MAX_FRAMES);
C_ASSERT(PERIOD_FRAMES == DEVICE_PERIOD);

/* Who asks, from the token of the connection */
typedef struct _CALLER
{
    WCHAR User[128];            /* SID */
    POWNER Owner;
    BOOL System;
    BOOL Person;                /* Signed in at this PC, not a service or a visitor over the network */
    BOOL Sandboxed;             /* A program that was given fewer rights than its user has */
} CALLER, *PCALLER;

typedef struct _SESSION
{
    LIST_ENTRY Entry;
    HANDLE Process;
    ULONG Streams;
    AE_SESSION_INFO Info;
    PROGRAM Program;
    POWNER Owner;
    BOOL System;                /* PawOS's own sounds, which everybody may turn down */
    GUID Wanted;                /* The device the user sent it to, or zero */
} SESSION, *PSESSION;

typedef struct _STREAM
{
    LIST_ENTRY Entry;
    PSESSION Session;
    PAE_RING Ring;
    HANDLE Event;
    ULONG Frames;
    ULONG Channels;
    BOOL Recording;             /* The engine produces, the program consumes */
    BOOL Loopback;
    BOOL Running;
    BOOL System;
    POWNER Owner;               /* It records for this user */
    GUID DeviceId;              /* The device the program chose, or zero */
    BOOL Follows;               /* That was the default. The stream goes along when it changes. */
    PDEVICE Device;             /* Where it is now. NULL: a device that's gone, so silence. */
    ULONG Generation;           /* DevicesGeneration when Device was looked up, or 0 */
    LONG64 Position;            /* Our own counter: Read, or Write when recording */
    LONG64 Played;
    ULONG InBuffer[IN_BUFFERS];
} STREAM, *PSTREAM;

typedef struct _PLAY_BUFFER
{
    WAVEHDR Header;
    SHORT Data[PERIOD_FRAMES * AE_CHANNELS];
} PLAY_BUFFER;

static CRITICAL_SECTION EngineLock;     /* Guards all of the below */
static LIST_ENTRY StreamList, SessionList;
static ULONG SessionCount;
static LONG ConnectionCount;
static HANDLE EngineEvent;
static LARGE_INTEGER Frequency;

static HWAVEOUT hWaveOut;
static HWAVEIN hWaveIn;
static PLAY_BUFFER PlayBuffers[PLAY_BUFFERS_MAX];
static PLAY_BUFFER RecordBuffers[RECORD_BUFFERS];
static ULONG PlayBufferCount = PLAY_BUFFERS_MIN;
static ULONG NextPlayBuffer, NextRecordBuffer;
static float Mix[PERIOD_FRAMES * AE_CHANNELS];
static float MixAround[PERIOD_FRAMES * AE_SURROUND];
static float DevicePeak[2][AE_CHANNELS];    /* By flow */

/* The switch for virtual surround, and whether something else than headphones plays now */
static const WCHAR SoundKey[] = L"SOFTWARE\\PawOS\\Sound";
static const WCHAR SurroundValue[] = L"HeadphoneSurround";
static volatile BOOL SurroundOn, SpeakersPlay;
static volatile BOOL PlaysAround;                    /* A stream with eight channels is running */
static HANDLE JackEvent;
static volatile BOOL DevicesChanged, UsbPlays;
static volatile ULONG ChangeTime;
static HANDLE SaveEvent;
static const GUID ZeroId;

/* A device without a card that plays instead (Bluetooth headphones): it listens in, and the card stays closed */
static PSTREAM TakenOver;
static ULONG DelayPeriods;
static WCHAR OtherDevice[AE_NAME_LENGTH];

/* The same for recording: this stream brings the sound of a microphone (Bluetooth headsets) */
static PSTREAM Headset;
static WCHAR OtherMicrophone[AE_NAME_LENGTH];

/* WINMM **********************************************************************/

/*
 * winmm looks for the sound card only once, when it's loaded. This service
 * starts before the drivers do, so load it when a program first asks, and
 * again for as long as there's no card.
 */
#define WINMM_FUNCTIONS(X) \
    X(waveOutReset) \
    X(waveOutUnprepareHeader) \
    X(waveOutClose) \
    X(waveOutWrite) \
    X(waveOutPrepareHeader) \
    X(waveOutOpen) \
    X(waveInReset) \
    X(waveInUnprepareHeader) \
    X(waveInClose) \
    X(waveInOpen) \
    X(waveInPrepareHeader) \
    X(waveInAddBuffer) \
    X(waveInStart) \
    X(waveInGetNumDevs) \
    X(waveInGetDevCapsW) \
    X(waveOutGetNumDevs) \
    X(waveOutMessage) \
    X(waveOutGetDevCapsW)

static struct
{
#define X(Name) __typeof__(Name) *Name;
    WINMM_FUNCTIONS(X)
#undef X
} Mm;
static HMODULE hWinmm;

/* Called with the engine lock held */
static BOOL
LoadWinmm(VOID)
{
    if (hWinmm)
    {
        if (hWaveOut || hWaveIn || Mm.waveOutGetNumDevs() || Mm.waveInGetNumDevs())
            return TRUE;

        /*
         * Too early, or no sound card. Freeing winmm wouldn't help: it and its drivers
         * hold on to each other, so it would keep its empty list forever.
         */
        Mm.waveOutMessage((HWAVEOUT)(UINT_PTR)WAVE_MAPPER, AE_WINMM_LOOK_AGAIN, 0, 0);
        return TRUE;
    }

    hWinmm = LoadLibraryW(L"winmm.dll");
    if (!hWinmm)
        return FALSE;

#define X(Name) \
    Mm.Name = (PVOID)GetProcAddress(hWinmm, #Name); \
    if (!Mm.Name) \
    { \
        FreeLibrary(hWinmm); \
        hWinmm = NULL; \
        return FALSE; \
    }
    WINMM_FUNCTIONS(X)
#undef X
    return TRUE;
}


/*
 * Who plugs in a headset wants to hear it there, so the last USB device wins over
 * the PC's own chip. The driver's name for its devices starts with "USB".
 */
static UINT
PickDevice(BOOL Capture, UINT Otherwise)
{
    UINT i, Count = Capture ? Mm.waveInGetNumDevs() : Mm.waveOutGetNumDevs();

    for (i = Count; i-- > 0;)
    {
        WAVEOUTCAPSW Out;
        WAVEINCAPSW In;
        PCWSTR Name;

        if (Capture)
        {
            if (Mm.waveInGetDevCapsW(i, &In, sizeof(In)) != MMSYSERR_NOERROR)
                continue;
            Name = In.szPname;
        }
        else
        {
            if (Mm.waveOutGetDevCapsW(i, &Out, sizeof(Out)) != MMSYSERR_NOERROR)
                continue;
            Name = Out.szPname;
        }
        if (Name[0] == 'U' && Name[1] == 'S' && Name[2] == 'B')
            return i;
    }
    return Otherwise;
}

/* SESSIONS *******************************************************************/

static VOID
FreeSession(PSESSION Session)
{
    RemoveEntryList(&Session->Entry);
    SessionCount--;
    CloseHandle(Session->Process);
    free(Session);
}

static VOID
PurgeSessions(VOID)
{
    PLIST_ENTRY Entry = SessionList.Flink;

    while (Entry != &SessionList)
    {
        PSESSION Session = CONTAINING_RECORD(Entry, SESSION, Entry);

        Entry = Entry->Flink;
        if (!Session->Streams && WaitForSingleObject(Session->Process, 0) == WAIT_OBJECT_0)
            FreeSession(Session);
    }
}

static BOOL
IsSessionActive(PSESSION Session)
{
    PLIST_ENTRY Entry;

    for (Entry = StreamList.Flink; Entry != &StreamList; Entry = Entry->Flink)
    {
        PSTREAM Stream = CONTAINING_RECORD(Entry, STREAM, Entry);

        if (Stream->Session == Session && Stream->Running)
            return TRUE;
    }
    return FALSE;
}

static PSESSION
FindSession(const AE_SESSION_INFO *Info)
{
    PLIST_ENTRY Entry;

    for (Entry = SessionList.Flink; Entry != &SessionList; Entry = Entry->Flink)
    {
        PSESSION Session = CONTAINING_RECORD(Entry, SESSION, Entry);

        if (Session->Info.Pid == Info->Pid &&
            Session->Info.Flow == Info->Flow &&
            IsEqualGUID(&Session->Info.Guid, &Info->Guid))
        {
            return Session;
        }
    }
    return NULL;
}

/* Nobody can see or change what the programs of another user do */
static BOOL
MayTouch(const CALLER *Caller, PSESSION Session)
{
    return Session->Owner == Caller->Owner || Session->System;
}

/* Process is the program that asks. Only it can make sessions of its own. */
static PSESSION
GetSession(const AE_SESSION_INFO *Info, HANDLE Process, ULONG Pid, const CALLER *Caller)
{
    PSESSION Session;

    PurgeSessions();

    Session = FindSession(Info);
    if (Session && !MayTouch(Caller, Session))
        return NULL;
    if (Session || Info->Pid != Pid || SessionCount >= MAX_SESSIONS)
        return Session;

    Session = calloc(1, sizeof(*Session));
    if (!Session)
        return NULL;

    if (!DuplicateHandle(GetCurrentProcess(), Process, GetCurrentProcess(),
                         &Session->Process, SYNCHRONIZE, FALSE, 0))
    {
        free(Session);
        return NULL;
    }

    Session->Owner = Caller->Owner;
    Session->System = Caller->System;
    Session->Info.Guid = Info->Guid;
    Session->Info.Pid = Pid;
    Session->Info.Flow = Info->Flow;
    Session->Info.Volume = 1.0f;
    Session->Info.Channels[0] = Session->Info.Channels[1] = 1.0f;
    IdentifyProgram(Process, &Session->Program);
    RecallVolume(&Session->Program, Info->Flow == AE_FLOW_CAPTURE,
                 &Session->Info.Volume, &Session->Info.Mute);
    RecallDevice(&Session->Program, Info->Flow == AE_FLOW_CAPTURE, &Session->Wanted);
    InsertTailList(&SessionList, &Session->Entry);
    SessionCount++;
    return Session;
}

static float
CheckVolume(float Volume)
{
    /* Written so that a NaN ends up as 0 */
    if (!(Volume > 0.0f))
        return 0.0f;
    return Volume > 1.0f ? 1.0f : Volume;
}

static VOID
ChangeSession(PSESSION Session, const AE_REQUEST *Request)
{
    ULONG i;

    if (Request->Fields & AE_FIELD_VOLUME)
        Session->Info.Volume = CheckVolume(Request->Session.Volume);
    if (Request->Fields & AE_FIELD_MUTE)
        Session->Info.Mute = Request->Session.Mute != 0;
    if (Request->Fields & AE_FIELD_CHANNELS)
    {
        for (i = 0; i < AE_CHANNELS; i++)
            Session->Info.Channels[i] = CheckVolume(Request->Session.Channels[i]);
    }
    if (Request->Fields & AE_FIELD_NAME)
    {
        memcpy(Session->Info.Name, Request->Session.Name, sizeof(Session->Info.Name));
        Session->Info.Name[AE_NAME_LENGTH - 1] = UNICODE_NULL;
    }
}

/* MIXING *********************************************************************/

/* Falls slowly, so that a bar that shows it doesn't flicker */
static VOID
LowerPeak(float *Peak)
{
    ULONG i;

    for (i = 0; i < AE_CHANNELS; i++)
        Peak[i] = Peak[i] > 0.001f ? Peak[i] * 0.9f : 0.0f;
}

static VOID
RaisePeak(float *Peak, const float *Data, ULONG Count)
{
    ULONG i, c;

    for (i = 0; i < Count; i++)
    {
        for (c = 0; c < AE_CHANNELS; c++)
        {
            float Sample = *Data++;

            if (Sample < 0.0f)
                Sample = -Sample;
            if (Sample > Peak[c])
                Peak[c] = Sample > 1.0f ? 1.0f : Sample;
        }
    }
}

/*
 * Where a stream plays or records now. A program that plays into a device that's
 * gone is heard on the default one. One that records gets silence then, never
 * some other microphone.
 */
static PDEVICE
StreamDevice(PSTREAM Stream)
{
    ULONG Flow = Stream->Session->Info.Flow;
    POWNER Owner = Stream->Session->Owner;
    PDEVICE Device = NULL;

    if (Stream->Generation == DevicesGeneration)
        return Stream->Device;

    if (!Stream->Loopback && !IsEqualGUID(&Stream->Session->Wanted, &ZeroId))
        Device = FindDevice(Owner, &Stream->Session->Wanted);

    if (!Device)
    {
        if (IsEqualGUID(&Stream->DeviceId, &ZeroId))
            Device = Stream->Loopback ? Speakers : DefaultDevice(Owner, Flow);
        else if (Stream->Follows)
            Device = DefaultDevice(Owner, Flow);
        else
            Device = FindDevice(Owner, &Stream->DeviceId);
    }
    if (!Device && !Stream->Recording)
        Device = DefaultDevice(Owner, AE_FLOW_RENDER);

    Stream->Device = Device;
    Stream->Generation = DevicesGeneration;
    return Device;
}

/* Whether somebody records from a made-up device, so the mixing has to go on */
static BOOL
AnyRecordsMadeUp(VOID)
{
    PLIST_ENTRY Entry;

    for (Entry = StreamList.Flink; Entry != &StreamList; Entry = Entry->Flink)
    {
        PSTREAM Stream = CONTAINING_RECORD(Entry, STREAM, Entry);

        if (Stream->Running && Stream->Recording && !Stream->Loopback && StreamDevice(Stream) != Microphone)
            return TRUE;
    }
    return FALSE;
}

/* The real microphone is only open while its sound gets to somebody */
static BOOL
MicrophoneNeeded(PBOOL Monitored)
{
    PLIST_ENTRY Entry;

    *Monitored = DeviceReaches(Microphone, Speakers);
    if (*Monitored)
        return TRUE;

    for (Entry = StreamList.Flink; Entry != &StreamList; Entry = Entry->Flink)
    {
        PSTREAM Stream = CONTAINING_RECORD(Entry, STREAM, Entry);

        if (Stream->Running && Stream->Recording && StreamDevice(Stream) &&
            (StreamDevice(Stream) == Microphone || DeviceReaches(Microphone, StreamDevice(Stream))))
        {
            return TRUE;
        }
    }
    return FALSE;
}

/* Whether a stream like that is running */
static BOOL
AnyRunning(BOOL Recording, BOOL Loopback)
{
    PLIST_ENTRY Entry;

    for (Entry = StreamList.Flink; Entry != &StreamList; Entry = Entry->Flink)
    {
        PSTREAM Stream = CONTAINING_RECORD(Entry, STREAM, Entry);

        if (Stream != TakenOver && Stream != Headset && Stream->Running && Stream->Recording == Recording && Stream->Loopback == Loopback)
            return TRUE;
    }
    return FALSE;
}

static VOID
PublishPlayed(PSTREAM Stream)
{
    LARGE_INTEGER Now;
    LONG64 Played = Stream->Position;
    ULONG i;

    for (i = 0; i < IN_BUFFERS; i++)
        Played -= Stream->InBuffer[i];
    if (Played > Stream->Played)
        Stream->Played = Played;

    QueryPerformanceCounter(&Now);
    InterlockedIncrement(&Stream->Ring->Sequence);
    Stream->Ring->Played = Stream->Played;
    Stream->Ring->PlayedTime = Now.QuadPart;
    InterlockedIncrement(&Stream->Ring->Sequence);
}

static VOID
AddStream(PSTREAM Stream, ULONG BufferIndex)
{
    PAE_RING Ring = Stream->Ring;
    PSESSION Session = Stream->Session;
    LONG64 Write = Ring->Write, Flush = Ring->Flush;
    float Left, Right, Gain[AE_SURROUND], Frame[AE_CHANNELS];
    PDEVICE Device = StreamDevice(Stream);
    float *Out = DeviceMix(Device);
    BOOL Around = Stream->Channels == AE_SURROUND && Device == Speakers;
    ULONG Count = 0, Index, i, c;

    MemoryBarrier();

    /* The counters come from the program, so only believe what can be true */
    if (Flush > Stream->Position && Flush <= Write)
        Stream->Position = Flush;
    if (Write > Stream->Position)
        Count = (ULONG)min(Write - Stream->Position, PERIOD_FRAMES);
    if (Write - Stream->Position > Stream->Frames)
        Count = 0;

    Left = Right = Session->Info.Mute ? 0.0f : Session->Info.Volume;
    Left *= Session->Info.Channels[0];
    Right *= Session->Info.Channels[1];

    Index = (ULONG)((ULONG64)Stream->Position % Stream->Frames);
    if (Stream->Channels == AE_SURROUND)
    {
        Gain[0] = Gain[4] = Gain[6] = Left;
        Gain[1] = Gain[5] = Gain[7] = Right;
        Gain[2] = Gain[3] = (Left + Right) * 0.5f;

        for (i = 0; i < Count; i++)
        {
            Frame[0] = Frame[1] = 0.0f;
            for (c = 0; c < AE_SURROUND; c++)
            {
                float Sample = Ring->Data[Index * AE_SURROUND + c] * Gain[c];

                if (!(Sample > -8.0f && Sample < 8.0f))
                    Sample = 0.0f;
                if (Around)
                    MixAround[i * AE_SURROUND + c] += Sample;
                Frame[0] += Sample * SurroundPlain[c][0];
                Frame[1] += Sample * SurroundPlain[c][1];
            }
            if (!Around)
            {
                /* A made-up device has two channels */
                Out[i * 2] += Frame[0];
                Out[i * 2 + 1] += Frame[1];
            }
            RaisePeak(Session->Info.Peak, Frame, 1);
            if (++Index == Stream->Frames)
                Index = 0;
        }
    }
    else for (i = 0; i < Count; i++)
    {
        Frame[0] = Ring->Data[Index * 2] * Left;
        Frame[1] = Ring->Data[Index * 2 + 1] * Right;
        /* Written so that a NaN is left out */
        if (!(Frame[0] > -8.0f && Frame[0] < 8.0f))
            Frame[0] = 0.0f;
        if (!(Frame[1] > -8.0f && Frame[1] < 8.0f))
            Frame[1] = 0.0f;
        Out[i * 2] += Frame[0];
        Out[i * 2 + 1] += Frame[1];
        RaisePeak(Session->Info.Peak, Frame, 1);
        if (++Index == Stream->Frames)
            Index = 0;
    }

    MemoryBarrier();
    Stream->Position += Count;
    Ring->Read = Stream->Position;
    Stream->InBuffer[BufferIndex] = Count;
}

/*
 * With several people signed in, only the programs of the one at the screen
 * hear anything. The others would listen in on that person.
 */
static BOOL
MayHear(PSTREAM Stream)
{
    return Stream->System || OwnerAtScreen(Stream->Owner);
}

/* Hands recorded sound to a program */
static VOID
FeedStream(PSTREAM Stream, const float *Data, ULONG Count)
{
    PAE_RING Ring = Stream->Ring;
    LONG64 Used = Stream->Position - Ring->Read;
    BOOL Hears = MayHear(Stream);
    ULONG Index, i;

    if (Used < 0 || Used + Count > Stream->Frames)
    {
        /* The program is too slow. It keeps what it has and loses this part. */
        InterlockedIncrement(&Ring->Lost);
    }
    else
    {
        Index = (ULONG)((ULONG64)Stream->Position % Stream->Frames);
        for (i = 0; i < Count; i++)
        {
            Ring->Data[Index * 2] = Hears ? Data[i * 2] : 0.0f;
            Ring->Data[Index * 2 + 1] = Hears ? Data[i * 2 + 1] : 0.0f;
            if (++Index == Stream->Frames)
                Index = 0;
        }
        MemoryBarrier();
        Stream->Position += Count;
        Stream->Played = Stream->Position;
        Ring->Write = Stream->Position;
        PublishPlayed(Stream);
    }

    if (Stream->Event)
        SetEvent(Stream->Event);
}

/* What a device other than the microphone has now */
static VOID
FeedMade(PSTREAM Stream)
{
    static const float Silence[PERIOD_FRAMES * AE_CHANNELS];
    PDEVICE Device = StreamDevice(Stream);
    const float *Data = Silence;

    if (Device == Speakers)
        Data = Mix;
    else if (Device)
        Data = DeviceMix(Device);

    if (!Stream->Loopback)
    {
        LowerPeak(Stream->Session->Info.Peak);
        RaisePeak(Stream->Session->Info.Peak, Data, PERIOD_FRAMES);
    }
    FeedStream(Stream, Data, PERIOD_FRAMES);
}

/* Makes the next 10 ms and tells the programs that there's room again */
static VOID
MixPeriod(ULONG BufferIndex, BOOL OnDevice)
{
    PLIST_ENTRY Entry;
    BOOL Around = FALSE;
    ULONG i;

    DevicesClear();
    memset(MixAround, 0, sizeof(MixAround));

    for (Entry = SessionList.Flink; Entry != &SessionList; Entry = Entry->Flink)
    {
        PSESSION Session = CONTAINING_RECORD(Entry, SESSION, Entry);

        if (Session->Info.Flow == AE_FLOW_RENDER)
            LowerPeak(Session->Info.Peak);
    }
    LowerPeak(DevicePeak[AE_FLOW_RENDER]);

    for (Entry = StreamList.Flink; Entry != &StreamList; Entry = Entry->Flink)
    {
        PSTREAM Stream = CONTAINING_RECORD(Entry, STREAM, Entry);

        if (Stream->Recording || Stream == Headset)
            continue;

        Stream->InBuffer[BufferIndex] = 0;
        if (Stream->Running)
        {
            AddStream(Stream, BufferIndex);
            if (Stream->Channels == AE_SURROUND && StreamDevice(Stream) == Speakers)
                Around = TRUE;
            if (!OnDevice)
                Stream->InBuffer[BufferIndex] = 0;
        }
        PublishPlayed(Stream);
        if (Stream->Running && Stream->Event)
            SetEvent(Stream->Event);
    }

    DevicesRun();
    memcpy(Mix, DeviceMix(Speakers), sizeof(Mix));

    if (Around != PlaysAround)
    {
        PlaysAround = Around;
        SetEvent(JackEvent);
    }
    if (Around || SurroundBusy())
        SurroundMix(MixAround, Mix, PERIOD_FRAMES, SurroundOn && (TakenOver || !SpeakersPlay));

    for (i = 0; i < RTL_NUMBER_OF(Mix); i++)
    {
        if (Mix[i] > 1.0f)
            Mix[i] = 1.0f;
        else if (Mix[i] < -1.0f)
            Mix[i] = -1.0f;
    }
    RaisePeak(DevicePeak[AE_FLOW_RENDER], Mix, PERIOD_FRAMES);

    for (Entry = StreamList.Flink; Entry != &StreamList; Entry = Entry->Flink)
    {
        PSTREAM Stream = CONTAINING_RECORD(Entry, STREAM, Entry);

        if (Stream->Recording && Stream->Running &&
            (Stream->Loopback || StreamDevice(Stream) != Microphone))
        {
            FeedMade(Stream);
        }
    }
}

/* THE DEVICES ****************************************************************/

static VOID
FillFormat(WAVEFORMATEX *Format)
{
    Format->wFormatTag = WAVE_FORMAT_PCM;
    Format->nChannels = AE_CHANNELS;
    Format->nSamplesPerSec = ENGINE_RATE;
    Format->wBitsPerSample = 16;
    Format->nBlockAlign = AE_CHANNELS * sizeof(SHORT);
    Format->nAvgBytesPerSec = ENGINE_RATE * Format->nBlockAlign;
    Format->cbSize = 0;
}

static VOID
ClosePlayback(VOID)
{
    PLIST_ENTRY Entry;
    ULONG i;

    Mm.waveOutReset(hWaveOut);
    for (i = 0; i < PLAY_BUFFERS_MAX; i++)
    {
        if (PlayBuffers[i].Header.dwFlags & WHDR_PREPARED)
            Mm.waveOutUnprepareHeader(hWaveOut, &PlayBuffers[i].Header, sizeof(WAVEHDR));
    }
    Mm.waveOutClose(hWaveOut);
    hWaveOut = NULL;

    for (Entry = StreamList.Flink; Entry != &StreamList; Entry = Entry->Flink)
    {
        PSTREAM Stream = CONTAINING_RECORD(Entry, STREAM, Entry);

        if (!Stream->Recording)
        {
            memset(Stream->InBuffer, 0, sizeof(Stream->InBuffer));
            PublishPlayed(Stream);
        }
    }
}

static BOOL
QueuePlayBuffer(ULONG Index)
{
    WAVEHDR *Header = &PlayBuffers[Index].Header;

    Header->dwFlags &= ~WHDR_DONE;
    return Mm.waveOutWrite(hWaveOut, Header, sizeof(*Header)) == MMSYSERR_NOERROR;
}

static BOOL
AddPlayBuffer(ULONG Index)
{
    WAVEHDR *Header = &PlayBuffers[Index].Header;

    memset(&PlayBuffers[Index], 0, sizeof(PlayBuffers[Index]));
    Header->lpData = (LPSTR)PlayBuffers[Index].Data;
    Header->dwBufferLength = sizeof(PlayBuffers[Index].Data);
    return Mm.waveOutPrepareHeader(hWaveOut, Header, sizeof(*Header)) == MMSYSERR_NOERROR &&
           QueuePlayBuffer(Index);
}

static BOOL
OpenPlayback(VOID)
{
    WAVEFORMATEX Format;
    MMRESULT Result;
    UINT Device;
    ULONG i;

    if (!LoadWinmm())
        return FALSE;

    FillFormat(&Format);
    Device = PickDevice(FALSE, WAVE_MAPPER);
    Result = Mm.waveOutOpen(&hWaveOut, Device, &Format, (DWORD_PTR)EngineEvent, 0, CALLBACK_EVENT);
    if (Result != MMSYSERR_NOERROR && Device != WAVE_MAPPER)
    {
        Device = WAVE_MAPPER;
        Result = Mm.waveOutOpen(&hWaveOut, Device, &Format, (DWORD_PTR)EngineEvent, 0, CALLBACK_EVENT);
    }
    UsbPlays = Device != WAVE_MAPPER;
    SetEvent(JackEvent);
    if (Result != MMSYSERR_NOERROR)
    {
        DPRINT("The device can't play now (%u)\n", Result);
        hWaveOut = NULL;
        return FALSE;
    }

    /* Start with silence. From then on each buffer that finishes asks for the next. */
    NextPlayBuffer = 0;
    memset(PlayBuffers, 0, sizeof(PlayBuffers));
    for (i = 0; i < PlayBufferCount; i++)
    {
        if (!AddPlayBuffer(i))
        {
            ClosePlayback();
            return FALSE;
        }
    }
    return TRUE;
}

static VOID
ContinuePlayback(VOID)
{
    ULONG Done = 0, Index, i;

    for (i = 0; i < PlayBufferCount; i++)
    {
        if (PlayBuffers[i].Header.dwFlags & WHDR_DONE)
            Done++;
    }

    if (Done == PlayBufferCount && PlayBufferCount < PLAY_BUFFERS_MAX && NextPlayBuffer == 0)
    {
        /* We came too late and there was a gap. Keep more ready from now on. */
        if (AddPlayBuffer(PlayBufferCount))
            PlayBufferCount++;
    }

    while (Done--)
    {
        Index = NextPlayBuffer;
        if (!(PlayBuffers[Index].Header.dwFlags & WHDR_DONE))
            break;

        MixPeriod(Index, TRUE);
        for (i = 0; i < RTL_NUMBER_OF(Mix); i++)
            PlayBuffers[Index].Data[i] = (SHORT)(Mix[i] * 32767.0f);

        if (!QueuePlayBuffer(Index))
        {
            DPRINT1("The device stopped playing\n");
            ClosePlayback();
            return;
        }
        NextPlayBuffer = (Index + 1) % PlayBufferCount;
    }
}

static VOID
CloseRecording(VOID)
{
    ULONG i;

    Mm.waveInReset(hWaveIn);
    for (i = 0; i < RECORD_BUFFERS; i++)
    {
        if (RecordBuffers[i].Header.dwFlags & WHDR_PREPARED)
            Mm.waveInUnprepareHeader(hWaveIn, &RecordBuffers[i].Header, sizeof(WAVEHDR));
    }
    Mm.waveInClose(hWaveIn);
    hWaveIn = NULL;
    DevicesForget();
}

static BOOL
OpenRecording(VOID)
{
    WAVEFORMATEX Format;
    MMRESULT Result;
    ULONG i;

    if (!LoadWinmm())
        return FALSE;

    FillFormat(&Format);
    Result = Mm.waveInOpen(&hWaveIn, PickDevice(TRUE, WAVE_MAPPER), &Format, (DWORD_PTR)EngineEvent, 0, CALLBACK_EVENT);
    if (Result != MMSYSERR_NOERROR)
        Result = Mm.waveInOpen(&hWaveIn, WAVE_MAPPER, &Format, (DWORD_PTR)EngineEvent, 0, CALLBACK_EVENT);
    if (Result != MMSYSERR_NOERROR)
    {
        DPRINT("The device can't record now (%u)\n", Result);
        hWaveIn = NULL;
        return FALSE;
    }

    NextRecordBuffer = 0;
    memset(RecordBuffers, 0, sizeof(RecordBuffers));
    for (i = 0; i < RECORD_BUFFERS; i++)
    {
        WAVEHDR *Header = &RecordBuffers[i].Header;

        Header->lpData = (LPSTR)RecordBuffers[i].Data;
        Header->dwBufferLength = sizeof(RecordBuffers[i].Data);
        if (Mm.waveInPrepareHeader(hWaveIn, Header, sizeof(*Header)) != MMSYSERR_NOERROR ||
            Mm.waveInAddBuffer(hWaveIn, Header, sizeof(*Header)) != MMSYSERR_NOERROR)
        {
            CloseRecording();
            return FALSE;
        }
    }
    Mm.waveInStart(hWaveIn);
    return TRUE;
}

/* What a microphone heard goes to every program that records */
static VOID
SpreadRecording(float *Data, ULONG Count)
{
    PLIST_ENTRY Entry;

    DevicesHear(Data, Count);
    LowerPeak(DevicePeak[AE_FLOW_CAPTURE]);
    RaisePeak(DevicePeak[AE_FLOW_CAPTURE], Data, Count);

    for (Entry = StreamList.Flink; Entry != &StreamList; Entry = Entry->Flink)
    {
        PSTREAM Stream = CONTAINING_RECORD(Entry, STREAM, Entry);

        if (Count && Stream->Recording && !Stream->Loopback && Stream->Running &&
            StreamDevice(Stream) == Microphone)
        {
            memcpy(Stream->Session->Info.Peak, DevicePeak[AE_FLOW_CAPTURE], sizeof(DevicePeak[0]));
            FeedStream(Stream, Data, Count);
        }
    }
}

/* Takes what the other microphone has brought, and tells it whether anybody listens */
static VOID
ContinueMicrophone(BOOL Wanted)
{
    static float Data[PERIOD_FRAMES * AE_CHANNELS];
    PAE_RING Ring = Headset->Ring;
    LONG64 Write = Ring->Write;
    ULONG Count, Index, i;

    if (Ring->Wanted != Wanted)
    {
        Ring->Wanted = Wanted;
        if (Headset->Event)
            SetEvent(Headset->Event);
    }

    MemoryBarrier();
    if (Write < Headset->Position || Write - Headset->Position > Headset->Frames)
        Headset->Position = Write; /* can't be true */
    while (Write > Headset->Position)
    {
        Count = (ULONG)min(Write - Headset->Position, PERIOD_FRAMES);
        Index = (ULONG)((ULONG64)Headset->Position % Headset->Frames);
        for (i = 0; i < Count * AE_CHANNELS; i++)
        {
            float Sample = Ring->Data[(Index * AE_CHANNELS + i) % (Headset->Frames * AE_CHANNELS)];

            Data[i] = Sample >= -1.0f && Sample <= 1.0f ? Sample : 0.0f; /* a NaN is left out as well */
        }
        Headset->Position += Count;
        if (Wanted)
            SpreadRecording(Data, Count);
    }
    Ring->Read = Headset->Position;
}

static VOID
ContinueRecording(VOID)
{
    static float Data[PERIOD_FRAMES * AE_CHANNELS];
    ULONG Count, i, n;

    for (n = 0; n < RECORD_BUFFERS; n++)
    {
        WAVEHDR *Header = &RecordBuffers[NextRecordBuffer].Header;

        if (!(Header->dwFlags & WHDR_DONE))
            break;

        Count = min(Header->dwBytesRecorded, sizeof(RecordBuffers[0].Data)) / (AE_CHANNELS * sizeof(SHORT));
        for (i = 0; i < Count * AE_CHANNELS; i++)
            Data[i] = RecordBuffers[NextRecordBuffer].Data[i] / 32768.0f;
        SpreadRecording(Data, Count);

        Header->dwFlags &= ~WHDR_DONE;
        Header->dwBytesRecorded = 0;
        if (Mm.waveInAddBuffer(hWaveIn, Header, sizeof(*Header)) != MMSYSERR_NOERROR)
        {
            DPRINT1("The device stopped recording\n");
            CloseRecording();
            return;
        }
        NextRecordBuffer = (NextRecordBuffer + 1) % RECORD_BUFFERS;
    }
}

static DWORD WINAPI
EngineThread(PVOID Parameter)
{
    ULONG LastPlay = 0, LastRecord = 0, LastPlayTry = 0, LastRecordTry = 0, Now, Wait;
    LONG64 ClockStart = 0, ClockPeriods = 0;
    LARGE_INTEGER Counter;
    BOOL Playing, Recording, Listening, Monitored, ClockRuns = FALSE;
    ULONG Slot = 0;

    UNREFERENCED_PARAMETER(Parameter);

    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);

    for (;;)
    {
        EnterCriticalSection(&EngineLock);

        Now = GetTickCount();

        if (DevicesChanged && (LONG)(Now - ChangeTime) >= CHANGE_WAIT_MS)
        {
            /* Let go of the device and look at all of them again */
            DevicesChanged = FALSE;
            if (hWaveOut)
                ClosePlayback();
            if (hWaveIn)
                CloseRecording();
            if (hWinmm)
                Mm.waveOutMessage((HWAVEOUT)(UINT_PTR)WAVE_MAPPER, AE_WINMM_LOOK_AGAIN, 0, 0);
            LastPlayTry = LastRecordTry = Now - RETRY_MS;
        }

        Playing = AnyRunning(FALSE, FALSE);
        Recording = MicrophoneNeeded(&Monitored);
        Listening = AnyRunning(TRUE, TRUE) || AnyRecordsMadeUp();
        if (Monitored)
            Playing = TRUE;     /* The user wants to hear the microphone */

        if (Playing)
            LastPlay = Now;
        if (Recording)
            LastRecord = Now;

        if (TakenOver)
        {
            if (hWaveOut)
                ClosePlayback();
        }
        else if (Playing && !hWaveOut && Now - LastPlayTry >= RETRY_MS)
        {
            LastPlayTry = Now;
            OpenPlayback();
        }
        else if (hWaveOut && !Playing && Now - LastPlay >= IDLE_CLOSE_MS)
        {
            ClosePlayback();
        }

        if (Headset)
        {
            if (hWaveIn)
                CloseRecording();
            ContinueMicrophone(Recording);
        }
        else if (Recording && !hWaveIn && Now - LastRecordTry >= RETRY_MS)
        {
            LastRecordTry = Now;
            OpenRecording();
        }
        else if (hWaveIn && !Recording && Now - LastRecord >= IDLE_CLOSE_MS)
        {
            CloseRecording();
        }

        if (hWaveIn)
            ContinueRecording();

        if (hWaveOut)
        {
            ClockRuns = FALSE;
            ContinuePlayback();
        }
        else if (Playing || Listening)
        {
            /* No device, but programs must not hang because of that. Go by the clock. */
            QueryPerformanceCounter(&Counter);
            if (!ClockRuns)
            {
                ClockRuns = TRUE;
                ClockStart = Counter.QuadPart;
                ClockPeriods = 0;
            }
            Counter.QuadPart = (Counter.QuadPart - ClockStart) * 100 / Frequency.QuadPart;
            if (Counter.QuadPart - ClockPeriods > 50)
                ClockPeriods = Counter.QuadPart - 1;
            for (; ClockPeriods < Counter.QuadPart; ClockPeriods++)
            {
                /* What is on its way to the other device counts as not played yet, so pictures and sound stay together */
                if (TakenOver && DelayPeriods)
                {
                    Slot = (Slot + 1) % DelayPeriods;
                    MixPeriod(Slot, TRUE);
                }
                else
                {
                    MixPeriod(0, FALSE);
                }
            }
        }
        else
        {
            ClockRuns = FALSE;
        }

        if (ClockRuns || (Headset && Recording))
            Wait = 5;
        else if (hWaveOut || hWaveIn || DevicesChanged)
            Wait = 100;
        else if (Playing || Recording)
            Wait = RETRY_MS;
        else
            Wait = INFINITE;

        LeaveCriticalSection(&EngineLock);

        WaitForSingleObject(EngineEvent, Wait);
    }

    return 0;
}

/* CONNECTIONS ****************************************************************/

static BOOL
TransferAll(HANDLE Pipe, PVOID Buffer, ULONG Length, BOOL Write)
{
    ULONG Done, Total = 0;

    while (Total < Length)
    {
        PUCHAR Data = (PUCHAR)Buffer + Total;

        if (!(Write ? WriteFile(Pipe, Data, Length - Total, &Done, NULL)
                    : ReadFile(Pipe, Data, Length - Total, &Done, NULL)) || !Done)
        {
            return FALSE;
        }
        Total += Done;
    }
    return TRUE;
}

static BOOL
IdentifyCaller(HANDLE Token, PCALLER Caller)
{
    SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};
    union
    {
        TOKEN_USER User;
        TOKEN_MANDATORY_LABEL Label;
        UCHAR Bytes[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    } Info;
    PSID Interactive;
    PWSTR Sid;
    ULONG Length;

    memset(Caller, 0, sizeof(*Caller));
    if (!GetTokenInformation(Token, TokenUser, &Info, sizeof(Info), &Length) ||
        !ConvertSidToStringSidW(Info.User.User.Sid, &Sid))
    {
        return FALSE;
    }
    lstrcpynW(Caller->User, Sid, RTL_NUMBER_OF(Caller->User));
    Caller->System = !wcscmp(Sid, L"S-1-5-18");
    LocalFree(Sid);

    Caller->Person = Caller->System;
    if (!Caller->System &&
        AllocateAndInitializeSid(&NtAuthority, 1, SECURITY_INTERACTIVE_RID, 0, 0, 0, 0, 0, 0, 0, &Interactive))
    {
        if (!CheckTokenMembership(Token, Interactive, &Caller->Person))
            Caller->Person = FALSE;
        FreeSid(Interactive);
    }

    Caller->Sandboxed = IsTokenRestricted(Token);
    if (GetTokenInformation(Token, TokenIntegrityLevel, &Info, sizeof(Info), &Length) &&
        *GetSidSubAuthority(Info.Label.Label.Sid, 0) < SECURITY_MANDATORY_MEDIUM_RID)
    {
        Caller->Sandboxed = TRUE;
    }

    EnterCriticalSection(&EngineLock);
    Caller->Owner = GetOwner(Caller->User);
    if (Caller->Owner && Caller->Person)
        OwnerSeen(Caller->Owner);
    LeaveCriticalSection(&EngineLock);
    SetEvent(SaveEvent);        /* That thread also looks who signs out */
    return Caller->Owner != NULL;
}

/* Opened with the rights of the program, so it can't name someone else's */
static HANDLE
OpenClient(HANDLE Pipe, ULONG Pid, PCALLER Caller)
{
    HANDLE Process, Token;
    BOOL Known = FALSE;

    if (!ImpersonateNamedPipeClient(Pipe))
    {
        DPRINT1("Can't act as the program (%lu)\n", GetLastError());
        return NULL;
    }
    Process = OpenProcess(PROCESS_DUP_HANDLE | PROCESS_QUERY_INFORMATION | SYNCHRONIZE, FALSE, Pid);
    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &Token))
        Token = NULL;
    if (!RevertToSelf())
    {
        /* Never go on with the wrong rights */
        ExitProcess(1);
    }

    if (Token)
    {
        Known = IdentifyCaller(Token, Caller);
        CloseHandle(Token);
    }
    if (!Known && Process)
    {
        CloseHandle(Process);
        Process = NULL;
    }
    return Process;
}

static VOID
DoHello(const AE_REQUEST *Request, PAE_REPLY Reply)
{
    MMRESULT Result = MMSYSERR_NODRIVER;

    EnterCriticalSection(&EngineLock);

    if (!LoadWinmm())
    {
        DPRINT1("Can't load winmm (%lu)\n", GetLastError());
    }
    else if (Request->Session.Flow == AE_FLOW_CAPTURE)
    {
        WAVEINCAPSW Caps;

        Result = Mm.waveInGetNumDevs() ? Mm.waveInGetDevCapsW(PickDevice(TRUE, 0), &Caps, sizeof(Caps)) : MMSYSERR_NODRIVER;
        if (Result == MMSYSERR_NOERROR)
            lstrcpynW(Reply->Session.Name, Caps.szPname, AE_NAME_LENGTH);
    }
    else
    {
        WAVEOUTCAPSW Caps;

        Result = Mm.waveOutGetNumDevs() ? Mm.waveOutGetDevCapsW(PickDevice(FALSE, 0), &Caps, sizeof(Caps)) : MMSYSERR_NODRIVER;
        if (Result == MMSYSERR_NOERROR)
            lstrcpynW(Reply->Session.Name, Caps.szPname, AE_NAME_LENGTH);
    }

    if (Request->Session.Flow == AE_FLOW_RENDER && TakenOver)
    {
        Result = MMSYSERR_NOERROR;
        lstrcpynW(Reply->Session.Name, OtherDevice, AE_NAME_LENGTH);
    }
    if (Request->Session.Flow == AE_FLOW_CAPTURE && Headset)
    {
        Result = MMSYSERR_NOERROR;
        lstrcpynW(Reply->Session.Name, OtherMicrophone, AE_NAME_LENGTH);
    }

    LeaveCriticalSection(&EngineLock);

    Reply->Status = Result == MMSYSERR_NOERROR ? S_OK : HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
}

static PSTREAM
OpenStream(const AE_REQUEST *Request, PAE_REPLY Reply, HANDLE Process, ULONG Pid, const GUID *DeviceId,
           const CALLER *Caller)
{
    PSTREAM Stream;
    HANDLE Section, Theirs;

    if (!Request->Frames || Request->Frames > MAX_RING_FRAMES ||
        (Request->Channels != AE_CHANNELS &&
         (Request->Channels != AE_SURROUND || Request->Loopback ||
          Request->Session.Flow == AE_FLOW_CAPTURE)))
    {
        Reply->Status = E_INVALIDARG;
        return NULL;
    }

    /* Services and visitors have no business with the microphone */
    if ((Request->Loopback || Request->Session.Flow == AE_FLOW_CAPTURE) && !Caller->Person)
    {
        Reply->Status = E_ACCESSDENIED;
        return NULL;
    }

    Reply->Status = E_OUTOFMEMORY;

    Stream = calloc(1, sizeof(*Stream));
    if (!Stream)
        return NULL;

    Section = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0,
                                 (ULONG)AE_RING_SIZE(Request->Frames, Request->Channels), NULL);
    if (Section)
        Stream->Ring = MapViewOfFile(Section, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, 0);
    if (!Stream->Ring ||
        !DuplicateHandle(GetCurrentProcess(), Section, Process, &Theirs,
                         FILE_MAP_READ | FILE_MAP_WRITE, FALSE, 0))
    {
        if (Stream->Ring)
            UnmapViewOfFile(Stream->Ring);
        if (Section)
            CloseHandle(Section);
        free(Stream);
        return NULL;
    }
    CloseHandle(Section);

    Stream->Frames = Request->Frames;
    Stream->Channels = Request->Channels;
    Stream->Loopback = Request->Loopback != 0;
    Stream->Recording = Stream->Loopback || Request->Session.Flow == AE_FLOW_CAPTURE;

    Stream->System = Caller->System;
    Stream->Owner = Caller->Owner;

    EnterCriticalSection(&EngineLock);
    Stream->Session = GetSession(&Request->Session, Process, Pid, Caller);
    if (Stream->Session)
    {
        PDEVICE Device = FindDevice(Caller->Owner, DeviceId);

        Stream->DeviceId = *DeviceId;
        Stream->Follows = Device && !Stream->Loopback && Device == DefaultDevice(Caller->Owner, Request->Session.Flow);
        Stream->Session->Streams++;
        InsertTailList(&StreamList, &Stream->Entry);
    }
    LeaveCriticalSection(&EngineLock);

    /* The program owns its handle from here, also when this fails */
    Reply->Section = (ULONG64)(ULONG_PTR)Theirs;

    if (!Stream->Session)
    {
        UnmapViewOfFile(Stream->Ring);
        free(Stream);
        return NULL;
    }

    Reply->Status = S_OK;
    return Stream;
}

/* Called with the engine lock held */
static VOID
ChangeDevice(PSTREAM Stream, ULONG Delay)
{
    PLIST_ENTRY Entry;

    TakenOver = Stream;
    DelayPeriods = Delay;
    for (Entry = StreamList.Flink; Entry != &StreamList; Entry = Entry->Flink)
    {
        PSTREAM Other = CONTAINING_RECORD(Entry, STREAM, Entry);

        memset(Other->InBuffer, 0, sizeof(Other->InBuffer));
    }
    SetEvent(EngineEvent);
}

/* Whether the program at the other end belongs to the system */
static BOOL
IsSystem(HANDLE Pipe)
{
    SID_IDENTIFIER_AUTHORITY Authority = { SECURITY_NT_AUTHORITY };
    BOOL System = FALSE;
    PSID Sid;

    if (AllocateAndInitializeSid(&Authority, 1, SECURITY_LOCAL_SYSTEM_RID, 0, 0, 0, 0, 0, 0, 0, &Sid))
    {
        if (ImpersonateNamedPipeClient(Pipe))
        {
            if (!CheckTokenMembership(NULL, Sid, &System))
                System = FALSE;
            RevertToSelf();
        }
        FreeSid(Sid);
    }
    return System;
}

static HRESULT
BringMicrophone(PSTREAM Stream, const AE_REQUEST *Request, HANDLE Pipe)
{
    HRESULT Result = S_OK;

    if (Stream->Recording || Stream->Channels != AE_CHANNELS)
        return E_INVALIDARG;
    if (!IsSystem(Pipe))
        return E_ACCESSDENIED;

    EnterCriticalSection(&EngineLock);
    if (Headset && Headset != Stream)
    {
        Result = HRESULT_FROM_WIN32(ERROR_BUSY);
    }
    else
    {
        lstrcpynW(OtherMicrophone, Request->Session.Name, AE_NAME_LENGTH);
        Headset = Stream;
        SetEvent(EngineEvent);
    }
    LeaveCriticalSection(&EngineLock);
    return Result;
}

static HRESULT
TakeOver(PSTREAM Stream, const AE_REQUEST *Request, HANDLE Pipe)
{
    HRESULT Result = S_OK;

    if (!Stream->Loopback)
        return E_INVALIDARG;

    /* Who gets this hears everything and can silence the PC */
    if (!IsSystem(Pipe))
        return E_ACCESSDENIED;

    EnterCriticalSection(&EngineLock);
    if (TakenOver && TakenOver != Stream)
    {
        Result = HRESULT_FROM_WIN32(ERROR_BUSY);
    }
    else
    {
        lstrcpynW(OtherDevice, Request->Session.Name, AE_NAME_LENGTH);
        ChangeDevice(Stream, min(Request->Index * ENGINE_RATE / 1000 / PERIOD_FRAMES, DELAY_PERIODS_MAX));
    }
    LeaveCriticalSection(&EngineLock);
    return Result;
}

static VOID
CloseStream(PSTREAM Stream)
{
    EnterCriticalSection(&EngineLock);
    if (TakenOver == Stream)
        ChangeDevice(NULL, 0);
    if (Headset == Stream)
    {
        Headset = NULL;
        DevicesForget();
        SetEvent(EngineEvent);
    }
    RemoveEntryList(&Stream->Entry);
    Stream->Session->Streams--;
    LeaveCriticalSection(&EngineLock);

    if (Stream->Event)
        CloseHandle(Stream->Event);
    UnmapViewOfFile(Stream->Ring);
    free(Stream);
}

static HRESULT
StartStream(PSTREAM Stream, const AE_REQUEST *Request, HANDLE Process)
{
    HANDLE Event = NULL;

    if (Request->Event &&
        !DuplicateHandle(Process, (HANDLE)(ULONG_PTR)Request->Event, GetCurrentProcess(),
                         &Event, EVENT_MODIFY_STATE, FALSE, 0))
    {
        return E_INVALIDARG;
    }

    EnterCriticalSection(&EngineLock);
    if (Stream->Event)
        CloseHandle(Stream->Event);
    Stream->Event = Event;
    Stream->Running = TRUE;
    LeaveCriticalSection(&EngineLock);

    SetEvent(EngineEvent);
    return S_OK;
}

static VOID
DoSession(const AE_REQUEST *Request, PAE_REPLY Reply, HANDLE Pipe, HANDLE Process, ULONG Pid,
          const CALLER *Caller)
{
    PSESSION Session = NULL;
    PPROGRAM Program = NULL;
    PLIST_ENTRY Entry;
    ULONG Index = 0;

    EnterCriticalSection(&EngineLock);

    if (Request->Op == AeEnumSession)
    {
        if (!Request->Index)
            PurgeSessions();
        for (Entry = SessionList.Flink; Entry != &SessionList; Entry = Entry->Flink)
        {
            Session = CONTAINING_RECORD(Entry, SESSION, Entry);
            if (Session->Info.Flow == Request->Session.Flow && MayTouch(Caller, Session) && Index++ == Request->Index)
                break;
            Session = NULL;
        }
    }
    else
    {
        Session = GetSession(&Request->Session, Process, Pid, Caller);
    }

    if (Session)
    {
        if (Request->Op == AeSetSession)
        {
            ChangeSession(Session, Request);

            /* What a program does to itself is its own business. This is for what
               the user chooses, in the volume window for example. */
            if (Session->Info.Pid != Pid && (Request->Fields & (AE_FIELD_VOLUME | AE_FIELD_MUTE)))
            {
                Program = malloc(sizeof(*Program));
                if (Program)
                    *Program = Session->Program;
            }
        }
        Reply->Session = Session->Info;
        Reply->Session.Active = IsSessionActive(Session);
        if (!Reply->Session.Active)
            memset(Reply->Session.Peak, 0, sizeof(Reply->Session.Peak));
        Reply->Status = S_OK;
    }
    else
    {
        Reply->Status = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    }

    LeaveCriticalSection(&EngineLock);

    if (Program)
    {
        /* Written with the rights of the program that asks, so a user can't use
           this service to write where they aren't allowed to */
        if (ImpersonateNamedPipeClient(Pipe))
        {
            RememberVolume(Program, Reply->Session.Flow == AE_FLOW_CAPTURE,
                           Reply->Session.Volume, Reply->Session.Mute);
            if (!RevertToSelf())
                ExitProcess(1);
        }
        free(Program);
    }
}

static VOID
DoPeak(const AE_REQUEST *Request, PAE_REPLY Reply)
{
    EnterCriticalSection(&EngineLock);
    if (Request->Session.Flow == AE_FLOW_CAPTURE ? hWaveIn || (Headset && Headset->Ring->Wanted) : AnyRunning(FALSE, FALSE))
        memcpy(Reply->Session.Peak, DevicePeak[Request->Session.Flow], sizeof(Reply->Session.Peak));
    LeaveCriticalSection(&EngineLock);
    Reply->Status = S_OK;
}

/* Kept for the whole PC. This service may write there, whoever asked. */
static VOID
DoSetSurround(const AE_REQUEST *Request, PAE_REPLY Reply)
{
    ULONG Value = Request->Index != 0;
    HKEY Key;

    SurroundOn = Value;
    SetEvent(JackEvent);

    Reply->Status = HRESULT_FROM_WIN32(RegCreateKeyExW(HKEY_LOCAL_MACHINE, SoundKey, 0, NULL, 0,
                                                       KEY_SET_VALUE, NULL, &Key, NULL));
    if (Reply->Status != S_OK)
        return;
    Reply->Status = HRESULT_FROM_WIN32(RegSetValueExW(Key, SurroundValue, 0, REG_DWORD,
                                                      (PBYTE)&Value, sizeof(Value)));
    RegCloseKey(Key);
}

static VOID
LoadSurround(VOID)
{
    ULONG Value, Type, Size = sizeof(Value);
    HKEY Key;

    if (!SurroundInit())
        DPRINT1("The table for surround sound is missing\n");

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, SoundKey, 0, KEY_QUERY_VALUE, &Key) != ERROR_SUCCESS)
        return;
    if (RegQueryValueExW(Key, SurroundValue, NULL, &Type, (PBYTE)&Value, &Size) == ERROR_SUCCESS &&
        Type == REG_DWORD && Size == sizeof(Value))
    {
        SurroundOn = Value != 0;
    }
    RegCloseKey(Key);
}

/* What's made for two ears sounds hollow from speakers. So while surround is
   in use, look what's plugged in. */
static DWORD WINAPI
JackThread(PVOID Parameter)
{
    UNREFERENCED_PARAMETER(Parameter);

    for (;;)
    {
        WaitForSingleObject(JackEvent, SurroundOn && PlaysAround ? JACK_CHECK_MS : INFINITE);
        if (SurroundOn)
            SpeakersPlay = BuiltInSpeakersPlay(UsbPlays);
    }
    return 0;
}

/* THE MADE-UP DEVICES ********************************************************/

static PSESSION
NextSession(const CALLER *Caller, ULONG Index)
{
    PLIST_ENTRY Entry;

    for (Entry = SessionList.Flink; Entry != &SessionList; Entry = Entry->Flink)
    {
        PSESSION Session = CONTAINING_RECORD(Entry, SESSION, Entry);

        /* Not the system's own: a mixer can't move those */
        if (Session->Owner == Caller->Owner && !Index--)
            return Session;
    }
    return NULL;
}

static VOID
GetPlayer(PSESSION Session, PAE_PLAYER_INFO Info)
{
    PDEVICE Device = DefaultDevice(Session->Owner, Session->Info.Flow);
    PLIST_ENTRY Entry;

    for (Entry = StreamList.Flink; Entry != &StreamList; Entry = Entry->Flink)
    {
        PSTREAM Stream = CONTAINING_RECORD(Entry, STREAM, Entry);

        /* A program that records what another device plays is told by that device */
        if (Stream->Session == Session && (!Stream->Loopback || Session->Info.Flow == AE_FLOW_CAPTURE))
        {
            Device = StreamDevice(Stream);
            if (Stream->Running)
                break;
        }
    }

    Info->Guid = Session->Info.Guid;
    Info->Pid = Session->Info.Pid;
    Info->Flow = Session->Info.Flow;
    Info->Active = IsSessionActive(Session);
    Info->Mute = Session->Info.Mute;
    Info->Volume = Session->Info.Volume;
    if (Info->Active)
        memcpy(Info->Peak, Session->Info.Peak, sizeof(Info->Peak));
    Info->Device = Device ? *DeviceId(Device) : ZeroId;
    Info->Wanted = Session->Wanted;
}

static VOID
DoDevices(const AE_REQUEST *Request, PAE_REPLY Reply, HANDLE Pipe, GUID *ConnectionDevice,
          const CALLER *Caller)
{
    static const HRESULT NotFound = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    POWNER Owner = Caller->Owner;
    AE_SESSION_INFO Key;
    PPROGRAM Program = NULL;
    PSESSION Session;
    PDEVICE Device;

    EnterCriticalSection(&EngineLock);

    switch (Request->Op)
    {
        case AeUseDevice:
            Reply->Status = S_OK;
            if (!IsEqualGUID(&Request->Device.Id, &ZeroId) && !FindDevice(Owner, &Request->Device.Id))
                Reply->Status = NotFound;
            else
                *ConnectionDevice = Request->Device.Id;
            break;

        case AeGetDevice:
        case AeEnumDevice:
            Device = Request->Op == AeGetDevice ? FindDevice(Owner, &Request->Device.Id) : NextDevice(Owner, Request->Index);
            Reply->Status = Device ? S_OK : NotFound;
            Reply->Section = DevicesGeneration;
            if (!Device)
                break;
            GetDevice(Owner, Device, &Reply->Device);
            if (Device == Speakers || Device == Microphone)
            {
                /* After surround, and also while nothing is mixed */
                memcpy(Reply->Device.Peak, DevicePeak[Device == Microphone ? AE_FLOW_CAPTURE : AE_FLOW_RENDER],
                       sizeof(Reply->Device.Peak));
            }
            break;

        case AeSetDevice:
            Reply->Status = SetDevice(Owner, &Request->Device, Request->Fields);
            break;

        case AeDeleteDevice:
            Reply->Status = DeleteDevice(Owner, &Request->Device.Id);
            break;

        case AeSetDefault:
            Reply->Status = Request->Index <= AE_FLOW_CAPTURE ?
                            SetDefaultDevice(Owner, &Request->Device.Id, Request->Index) : E_INVALIDARG;
            break;

        case AeEnumRoute:
            Reply->Status = GetRoute(Owner, Request->Index, &Reply->Route);
            break;

        case AeSetRoute:
            Reply->Status = SetRoute(Owner, &Request->Route);
            break;

        case AeDeleteRoute:
            Reply->Status = DeleteRoute(Owner, &Request->Route);
            break;

        case AeEnumPlayer:
            if (!Request->Index)
                PurgeSessions();
            Session = NextSession(Caller, Request->Index);
            Reply->Status = Session ? S_OK : NotFound;
            if (Session)
                GetPlayer(Session, &Reply->Player);
            break;

        case AeSetPlayer:
            Key.Guid = Request->Player.Guid;
            Key.Pid = Request->Player.Pid;
            Key.Flow = Request->Player.Flow;
            Session = FindSession(&Key);
            if (Session && Session->Owner != Owner)
                Session = NULL;
            Device = FindDevice(Owner, &Request->Player.Wanted);
            Reply->Status = Session ? S_OK : NotFound;
            if (!Session)
                break;
            if (!IsEqualGUID(&Request->Player.Wanted, &ZeroId) &&
                (!Device || (Key.Flow == AE_FLOW_CAPTURE ? Device == Speakers : Device == Microphone)))
            {
                Reply->Status = E_INVALIDARG;
                break;
            }
            Session->Wanted = Request->Player.Wanted;
            DevicesGeneration++;
            Program = malloc(sizeof(*Program));
            if (Program)
                *Program = Session->Program;
            break;
    }

    LeaveCriticalSection(&EngineLock);

    /* A new way for the microphone, for example. Mixer programs ask all the time, that's no reason to wake up. */
    if (Request->Op != AeGetDevice && Request->Op != AeEnumDevice &&
        Request->Op != AeEnumRoute && Request->Op != AeEnumPlayer)
    {
        SetEvent(EngineEvent);
    }
    if (DevicesUnsaved)
        SetEvent(SaveEvent);

    if (Program)
    {
        if (ImpersonateNamedPipeClient(Pipe))
        {
            RememberDevice(Program, Request->Player.Flow == AE_FLOW_CAPTURE, &Request->Player.Wanted);
            if (!RevertToSelf())
                ExitProcess(1);
        }
        free(Program);
    }
}

/* A fader that moves makes many changes, so wait until it rests */
static DWORD WINAPI
SaveThread(PVOID Parameter)
{
    BOOL Look = FALSE;

    UNREFERENCED_PARAMETER(Parameter);

    for (;;)
    {
        WaitForSingleObject(SaveEvent, Look ? LOOK_MS : INFINITE);
        Sleep(1000);
        Look = OwnersCheck(&EngineLock);
        if (DevicesUnsaved)
            DevicesSave(&EngineLock);
    }
    return 0;
}

/*
 * Playing and recording is for all programs of a person. Changing how the sound
 * goes, or what other programs do, isn't for one that was locked in a sandbox,
 * nor for services and visitors.
 */
static BOOL
MayAsk(const CALLER *Caller, const AE_REQUEST *Request, ULONG Pid)
{
    switch (Request->Op)
    {
        case AeSetSession:
            return !Request->Session.Pid || Request->Session.Pid == Pid ||
                   (Caller->Person && !Caller->Sandboxed);

        case AeSetSurround:
        case AeSetDevice:
        case AeDeleteDevice:
        case AeSetDefault:
        case AeSetRoute:
        case AeDeleteRoute:
        case AeSetPlayer:
            return Caller->Person && !Caller->Sandboxed;
    }
    return TRUE;
}

static DWORD WINAPI
ConnectionThread(PVOID Parameter)
{
    HANDLE Pipe = Parameter, Process = NULL;
    PSTREAM Stream = NULL;
    AE_REQUEST Request;
    AE_REPLY Reply;
    ULONG Pid = 0;
    GUID DeviceId = ZeroId;
    CALLER Caller;

    while (TransferAll(Pipe, &Request, sizeof(Request), FALSE))
    {
        if (!Process)
        {
            /* The first request says who it is */
            Pid = Request.Index;
            Process = OpenClient(Pipe, Pid, &Caller);
            if (!Process)
                break;
            if (Request.Op != AeHello)
                break;
        }

        memset(&Reply, 0, sizeof(Reply));
        Reply.Rate = ENGINE_RATE;
        Reply.PeriodFrames = PERIOD_FRAMES;
        Reply.Surround = SurroundOn;
        Reply.Status = E_INVALIDARG;

        if (Request.Version == AE_VERSION && !MayAsk(&Caller, &Request, Pid))
        {
            Reply.Status = E_ACCESSDENIED;
        }
        else if (Request.Version == AE_VERSION && Request.Op >= AeUseDevice)
        {
            DoDevices(&Request, &Reply, Pipe, &DeviceId, &Caller);
        }
        else if (Request.Version == AE_VERSION && Request.Session.Flow <= AE_FLOW_CAPTURE)
        {
            if (!Request.Session.Pid)
                Request.Session.Pid = Pid;

            switch (Request.Op)
            {
                case AeHello:
                    DoHello(&Request, &Reply);
                    break;

                case AeOpenStream:
                    if (!Stream)
                    {
                        Request.Session.Pid = Pid;
                        Stream = OpenStream(&Request, &Reply, Process, Pid, &DeviceId, &Caller);
                    }
                    break;

                case AeStart:
                    if (Stream)
                        Reply.Status = StartStream(Stream, &Request, Process);
                    break;

                case AeStop:
                    if (Stream)
                    {
                        EnterCriticalSection(&EngineLock);
                        Stream->Running = FALSE;
                        LeaveCriticalSection(&EngineLock);
                        Reply.Status = S_OK;
                    }
                    break;

                case AeGetSession:
                case AeSetSession:
                case AeEnumSession:
                    DoSession(&Request, &Reply, Pipe, Process, Pid, &Caller);
                    break;

                case AeGetPeak:
                    DoPeak(&Request, &Reply);
                    break;

                case AeTakeOver:
                    if (Stream)
                    {
                        Request.Session.Name[AE_NAME_LENGTH - 1] = 0;
                        Reply.Status = TakeOver(Stream, &Request, Pipe);
                    }
                    break;

                case AeBringMicrophone:
                    if (Stream)
                    {
                        Request.Session.Name[AE_NAME_LENGTH - 1] = 0;
                        Reply.Status = BringMicrophone(Stream, &Request, Pipe);
                    }
                    break;

                case AeSetSurround:
                    DoSetSurround(&Request, &Reply);
                    Reply.Surround = SurroundOn;
                    break;
            }
        }

        if (!TransferAll(Pipe, &Reply, sizeof(Reply), TRUE))
            break;
    }

    if (Stream)
        CloseStream(Stream);
    if (Process)
        CloseHandle(Process);
    DisconnectNamedPipe(Pipe);
    CloseHandle(Pipe);
    InterlockedDecrement(&ConnectionCount);
    return 0;
}

static DWORD WINAPI
ListenThread(PVOID Parameter)
{
    SECURITY_ATTRIBUTES Attributes = { sizeof(Attributes), NULL, FALSE };
    ULONG First = FILE_FLAG_FIRST_PIPE_INSTANCE;
    HANDLE Pipe, Thread;

    UNREFERENCED_PARAMETER(Parameter);

    /* Everyone on this PC may connect, but nobody from another one (NU) or without a name
       (AN). Only we may offer the pipe (no FILE_CREATE_PIPE_INSTANCE), and mmdevapi looks
       that it really is ours (O:SY). */
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"O:SYD:(D;;FA;;;NU)(D;;FA;;;AN)(A;;FA;;;SY)(A;;0x12019b;;;WD)", SDDL_REVISION_1,
            &Attributes.lpSecurityDescriptor, NULL))
    {
        DPRINT1("No security descriptor for the audio engine (%lu)\n", GetLastError());
        return 1;
    }

    for (;;)
    {
        Pipe = CreateNamedPipeW(AE_PIPE_NAME, PIPE_ACCESS_DUPLEX | First,
                                PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
                                PIPE_UNLIMITED_INSTANCES,
                                4096, 4096, 0, &Attributes);
        if (Pipe == INVALID_HANDLE_VALUE)
        {
            DPRINT1("Can't create the audio engine's pipe (%lu)\n", GetLastError());
            Sleep(1000);
            continue;
        }
        First = 0;

        if (!ConnectNamedPipe(Pipe, NULL) && GetLastError() != ERROR_PIPE_CONNECTED)
        {
            CloseHandle(Pipe);
            continue;
        }

        if (InterlockedIncrement(&ConnectionCount) <= MAX_CONNECTIONS)
        {
            Thread = CreateThread(NULL, 0, ConnectionThread, Pipe, 0, NULL);
            if (Thread)
            {
                CloseHandle(Thread);
                continue;
            }
        }
        InterlockedDecrement(&ConnectionCount);
        DisconnectNamedPipe(Pipe);
        CloseHandle(Pipe);
    }
}

/* A sound device came or went (pnp.c) */
VOID
AudioDevicesChanged(VOID)
{
    ChangeTime = GetTickCount();
    DevicesChanged = TRUE;
    if (EngineEvent)
        SetEvent(EngineEvent);
}

BOOL
StartAudioEngine(VOID)
{
    HANDLE Thread;

    InitializeCriticalSection(&EngineLock);
    InitializeListHead(&StreamList);
    InitializeListHead(&SessionList);
    QueryPerformanceFrequency(&Frequency);

    EngineEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    JackEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!EngineEvent || !JackEvent)
        return FALSE;

    SaveEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!SaveEvent)
        return FALSE;
    LoadSurround();
    DevicesInit();

    Thread = CreateThread(NULL, 0, JackThread, NULL, 0, NULL);
    if (!Thread)
        return FALSE;
    CloseHandle(Thread);

    Thread = CreateThread(NULL, 0, SaveThread, NULL, 0, NULL);
    if (!Thread)
        return FALSE;
    CloseHandle(Thread);

    Thread = CreateThread(NULL, 0, SeatThread, &EngineLock, 0, NULL);
    if (!Thread)
        return FALSE;
    CloseHandle(Thread);

    Thread = CreateThread(NULL, 0, EngineThread, NULL, 0, NULL);
    if (!Thread)
        return FALSE;
    CloseHandle(Thread);

    Thread = CreateThread(NULL, 0, ListenThread, NULL, 0, NULL);
    if (!Thread)
        return FALSE;
    CloseHandle(Thread);
    return TRUE;
}
